#include "Arsenal.h"

#include "Link.h"

#include "safetyhook.hpp"

#include "plugin.h"
#include "CCamera.h"
#include "CPedIntelligence.h"
#include "CPickup.h"
#include "CPlayerPed.h"
#include "CWorld.h"

namespace gtacraft::Arsenal
{
	namespace
	{
		constexpr int kSlots = 13;
		// Rounds no pickup or shop ever gives: a script's "unlimited" (missions give 30000).
		constexpr std::uint32_t kUnlimitedRounds = 10000;

		struct Seen
		{
			int           type = WEAPONTYPE_UNARMED;
			std::uint32_t ammo = 0;
		};
		std::array<Seen, kSlots> seen{};
		bool                     primed = false;  // seen is this CJ's
		CPlayerPed*              lastPlayer = nullptr;
		bool                     wasJetpack = false;  // CJ had the jetpack on
		bool                     resend = false;
		bool                     photoWanted = false;  // WantPhoto

		// The jetpack isn't a weapon: putting it on (its pickup, the ROCKETMAN cheat, a script) gives
		// CJ GTA's jetpack task.
		bool WearsJetpack(CPlayerPed* a_player)
		{
			return a_player->m_pIntelligence && a_player->m_pIntelligence->GetTaskJetPack();
		}

		void Prime(CPlayerPed* a_player)
		{
			for (int i = 0; i < kSlots; ++i) {
				seen[i] = { int(a_player->m_aWeapons[i].m_eWeaponType), a_player->m_aWeapons[i].m_nAmmoTotal };
			}
			wasJetpack = WearsJetpack(a_player);
			primed = true;
		}

		safetyhook::InlineHook pickupHook;

		// GTA collects a pickup when CJ is within reach of it, through floors and ceilings: Steve
		// jumping in the room below took the camera off the floor above. While Minecraft drives,
		// a pickup behind GTA's walls or floors isn't in reach: CJ is put out of its reach for its
		// update (and straight back).
		bool __fastcall PickupUpdate(CPickup* a_pickup, void*, CPlayerPed* a_ped, CVehicle* a_vehicle, int a_playerId)
		{
			CMatrix* m = a_ped && !a_vehicle && St().puppeting ? a_ped->m_matrix : nullptr;
			bool     blocked = false;
			if (m && a_pickup->m_pObject) {
				const CVector at = a_pickup->GetPosn();
				const CVector centre = m->pos;
				const float   dx = at.x - centre.x, dy = at.y - centre.y, dz = at.z - centre.z;
				if (dx * dx + dy * dy + dz * dz < 4.0f * 4.0f) {
					// Buildings only, glass and fences seen through; a little over the pickup, which
					// may rest in the floor it lies on.
					blocked = !CWorld::GetIsLineOfSightClear(centre, CVector(at.x, at.y, at.z + 0.3f), true, false, false, false, false, true, false);
				}
			}
			if (!blocked) {
				return pickupHook.thiscall<bool>(a_pickup, a_ped, a_vehicle, a_playerId);
			}
			const CVector saved = m->pos;
			m->pos.z += 20.0f;
			const bool removed = pickupHook.thiscall<bool>(a_pickup, a_ped, a_vehicle, a_playerId);
			m->pos = saved;
			return removed;
		}
	}

	void Resend()
	{
		resend = true;
	}

	bool Spray(CPlayerPed* a_player, bool a_want)
	{
		static bool spraying = false;
		static int  before = -1;
		bool        can = false;
		if (a_player && a_want) {
			const int slot = a_player->GetWeaponSlot(WEAPONTYPE_SPRAYCAN);
			can = slot >= 0 && slot < kSlots && a_player->m_aWeapons[slot].m_eWeaponType == WEAPONTYPE_SPRAYCAN && a_player->m_aWeapons[slot].m_nAmmoTotal > 0;
		}
		if (can && !spraying) {
			before = a_player->m_nSelectedWepSlot;
			a_player->SetCurrentWeapon(WEAPONTYPE_SPRAYCAN);
			spraying = true;
			Log("Minecraft sprays: CJ sprays with his can");
		} else if (!can && spraying) {
			if (a_player && before >= 0) {
				a_player->SetCurrentWeapon(before);
			}
			spraying = false;
		}
		return spraying;
	}

	void WantPhoto()
	{
		photoWanted = true;
	}

	void Photograph(CPlayerPed* a_player, bool a_can)
	{
		if (!std::exchange(photoWanted, false) || !a_player || !a_can) {
			return;
		}
		const int slot = a_player->GetWeaponSlot(WEAPONTYPE_CAMERA);
		if (slot < 0 || slot >= kSlots || a_player->m_aWeapons[slot].m_eWeaponType != WEAPONTYPE_CAMERA || a_player->m_aWeapons[slot].m_nAmmoTotal == 0) {
			Log("Minecraft took a photo through its spyglass, but CJ has no camera (or no film)");
			return;
		}
		// TakePhotograph only works looking through the camera (its first check): GTA's camera mode
		// for it is put on just for the call. The view itself is already Minecraft's (its FOV too:
		// a spyglass zooms like the camera does).
		CWeapon& camera = a_player->m_aWeapons[slot];
		CCam&    cam = TheCamera.m_aCams[TheCamera.m_nActiveCam];
		const auto mode = cam.m_nMode;
		cam.m_nMode = MODE_CAMERA;
		const bool taken = camera.TakePhotograph(a_player, nullptr);
		cam.m_nMode = mode;
		if (taken) {
			// As firing it would: one shot of film.
			camera.m_nAmmoTotal -= 1;
			if (camera.m_nAmmoInClip > 0) {
				camera.m_nAmmoInClip -= 1;
			}
		}
		Log("Minecraft took a photo through its spyglass: CJ's camera %s (%u shots left)", taken ? "took it" : "refused", camera.m_nAmmoTotal);
	}

	void Install()
	{
		pickupHook = safetyhook::create_inline(reinterpret_cast<void*>(0x457410), reinterpret_cast<void*>(&PickupUpdate));
		Log("pickup hook %s", pickupHook ? "ok" : "FAILED");
	}

	void PerFrame(CPlayerPed* a_player, bool a_mcInWorld, bool a_holding)
	{
		if (a_player != lastPlayer || a_holding) {
			lastPlayer = a_player;
			primed = false;
		}
		auto& link = Link::Get();
		if (!a_player || a_holding || !a_mcInWorld || !link.Valid()) {
			return;  // a pickup meanwhile is still new against seen when Minecraft is back
		}
		if (!primed) {
			Prime(a_player);  // a save's, a new game's or a restart's weapons: not picked up now
			resend = false;   // the world Minecraft opens for a save has its own
			return;
		}
		if (std::exchange(resend, false)) {
			for (int i = 0; i < kSlots; ++i) {
				if (seen[i].type != WEAPONTYPE_UNARMED) {
					link.PushInput(proto::kInGameWeapon, static_cast<std::uint16_t>(seen[i].type), seen[i].ammo >= kUnlimitedRounds ? proto::kRoundsUnlimited : 0);
				}
			}
			Log("Minecraft connected: CJ's weapons told to it again");
		}
		for (int i = 0; i < kSlots; ++i) {
			const CWeapon&      weapon = a_player->m_aWeapons[i];
			const int           type = int(weapon.m_eWeaponType);
			const std::uint32_t ammo = weapon.m_nAmmoTotal;
			Seen&               was = seen[i];
			// A slot holds one weapon of its kind: another type there is a new weapon (all its rounds
			// new), more rounds of the same are ammo. Fewer (GTA fired them in a drive-by, or took
			// them on Wasted) are nothing.
			const bool          fresh = type != was.type && type != WEAPONTYPE_UNARMED;
			const std::uint32_t gained = fresh ? ammo : ammo > was.ammo ? ammo - was.ammo : 0;
			// A script's unlimited rounds (a mission's gun) are Minecraft's Infinity while CJ has them,
			// not a whole inventory of arrows; the mission taking them (or the gun) away ends it.
			const bool wasUnlimited = was.type != WEAPONTYPE_UNARMED && was.ammo >= kUnlimitedRounds;
			const bool unlimited = type != WEAPONTYPE_UNARMED && ammo >= kUnlimitedRounds;
			if (wasUnlimited && (!unlimited || type != was.type)) {
				link.PushInput(proto::kInGameWeapon, static_cast<std::uint16_t>(was.type), proto::kRoundsLimited);
				Log("CJ's unlimited rounds for weapon %d are gone (%u left): Minecraft's Infinity too", was.type, type == was.type ? ammo : 0u);
			}
			const bool startsUnlimited = unlimited && (fresh || !wasUnlimited);
			was = { type, ammo };
			if (startsUnlimited) {
				link.PushInput(proto::kInGameWeapon, static_cast<std::uint16_t>(type), proto::kRoundsUnlimited);
				Log("CJ got weapon %d with unlimited rounds (%u): Minecraft's shoots with Infinity", type, ammo);
				continue;
			}
			if (unlimited) {
				continue;  // more of the unlimited: nothing new
			}
			if (fresh || (gained > 0 && type != WEAPONTYPE_UNARMED)) {
				link.PushInput(proto::kInGameWeapon, static_cast<std::uint16_t>(type), static_cast<std::int32_t>(std::min<std::uint32_t>(gained, 100000)));
				Log("CJ got weapon %d (%u rounds): Minecraft gives its own", type, gained);
			}
		}
		const bool jetpack = WearsJetpack(a_player);
		if (jetpack && !wasJetpack) {
			link.PushInput(proto::kInGameWeapon, proto::kGameJetpack, 1);
			Log("CJ put the jetpack on: Minecraft gives its own");
		}
		wasJetpack = jetpack;
		if (a_player->m_fArmour >= 1.0f) {
			const int points = static_cast<int>(std::lround(a_player->m_fArmour));
			a_player->m_fArmour = 0.0f;
			link.PushInput(proto::kInGameWeapon, static_cast<std::uint16_t>(WEAPONTYPE_ARMOUR), points);
			Log("CJ got %d armour: Minecraft's chestplate takes it", points);
		}
	}
}
