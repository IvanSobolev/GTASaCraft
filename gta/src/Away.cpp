// The Minecraft player in another dimension: GTA's world hidden around it (see Away.h).
#include "Away.h"

#include "BlockLights.h"
#include "Dig.h"
#include "Link.h"
#include "Mobs.h"

#include "safetyhook.hpp"

#include "plugin.h"
#include "CBuilding.h"
#include "CCarCtrl.h"
#include "CColModel.h"
#include "CObject.h"
#include "CPlayerPed.h"
#include "CPools.h"
#include "CPopulation.h"
#include "CStreaming.h"
#include "CTimeCycle.h"
#include "CVehicle.h"
#include "CWanted.h"
#include "CWaterLevel.h"
#include "CWorld.h"
#include "game_sa/common.h"

#include <atomic>
#include <unordered_map>

namespace gtacraft::Away
{
	namespace
	{
		constexpr float kSweepSeconds = 0.5f;    // newly streamed-in buildings and objects get hidden this often
		constexpr float kPortalSeconds = 0.5f;   // a vehicle stays this long in a nether portal before it goes
		constexpr float kQueryNear = 150.0f;     // metres: GTA's collision is around CJ this far
		constexpr float kQueryReveal = 160.0f;   // metres: hidden buildings whose origin is this near a queried column count again
		constexpr unsigned char kObjectGame = 1; // eObjectType: placed in the map (lamps, fences, crates)
		constexpr float kMapEdge = 3000.0f;      // GTA's map spans this far from its centre

		std::atomic<bool> active{ false };
		std::uint32_t     dimension = proto::kDimMirror;
		float             sweepTimer = 0.0f;
		float             savedPedDensity = 1.0f, savedCarDensity = 1.0f;

		// What GTA had for each entity hidden: restored when the player is back (if it's still the
		// same model there; GTA may have streamed it out and something else into its pool slot).
		struct Hidden
		{
			int   index;   // its slot in GTA's building or object pool
			bool  object;  // which pool
			short model;
			bool  visible, collision;
		};
		std::unordered_map<CEntity*, Hidden> hidden;

		bool StillThere(CEntity* a_entity, const Hidden& a_was)
		{
			CEntity* now = a_was.object ? static_cast<CEntity*>(CPools::ms_pObjectPool->GetAt(a_was.index))
			                            : static_cast<CEntity*>(CPools::ms_pBuildingPool->GetAt(a_was.index));
			return now == a_entity && now->m_nModelIndex == a_was.model;
		}

		// A vehicle in a portal: how long, and whether it has left every portal since it last went
		// through one (it arrives in the exit portal and would go straight back).
		float portalTime = 0.0f;
		bool  portalArmed = true;
		DWORD lastPortalSend = 0;

		safetyhook::InlineHook waterHook, cloudsHook, cloudsBottomHook, volumetricHook, sunHook;

		void __cdecl RenderWater()
		{
			if (!active.load(std::memory_order_relaxed)) {
				waterHook.ccall<void>();
			}
		}
		void __cdecl RenderClouds()
		{
			if (!active.load(std::memory_order_relaxed)) {
				cloudsHook.ccall<void>();
			}
		}
		void __cdecl RenderCloudsBottom()
		{
			if (!active.load(std::memory_order_relaxed)) {
				cloudsBottomHook.ccall<void>();
			}
		}
		void __cdecl RenderVolumetricClouds()
		{
			if (!active.load(std::memory_order_relaxed)) {
				volumetricHook.ccall<void>();
			}
		}
		void __cdecl DoSunAndMoon()
		{
			if (!active.load(std::memory_order_relaxed)) {
				sunHook.ccall<void>();
			}
		}

		void Hide(CEntity* a_entity, int a_index, bool a_object)
		{
			if (!a_entity->bIsVisible && !a_entity->bUsesCollision) {
				return;
			}
			hidden[a_entity] = { a_index, a_object, a_entity->m_nModelIndex, a_entity->bIsVisible, a_entity->bUsesCollision };
			a_entity->bIsVisible = false;
			a_entity->bUsesCollision = false;
		}

		// GTA's buildings (roads, LODs too) and the objects placed in its map: hidden, all over the
		// map (GTA streams more in as the player moves; the next sweep gets those).
		void Sweep()
		{
			auto* buildings = CPools::ms_pBuildingPool;
			for (int i = 0; buildings && i < buildings->m_nSize; ++i) {
				CBuilding* b = buildings->GetAt(i);
				if (b && !Dig::IsBlockBody(b)) {
					Hide(b, i, false);
				}
			}
			auto* objects = CPools::ms_pObjectPool;
			for (int i = 0; objects && i < objects->m_nSize; ++i) {
				CObject* o = objects->GetAt(i);
				if (o && o->m_nObjectType == kObjectGame) {
					Hide(o, i, true);
				}
			}
		}

		// GTA's random peds and traffic: gone, and no more come. Minecraft's monsters' stand-ins
		// (mission peds) and CJ's own vehicle stay.
		// Once, on the way out of GTA's world (none come after: their densities stay 0). GTA's own
		// clearing, as its scripts do it: it knows what may go (trains, cars someone is in, mission
		// things stay). Not around CJ: the car he came in or left by the portal stays his.
		void ClearPopulation(const CVector& a_keep)
		{
			constexpr float kWorld = 4000.0f, kKeep = 60.0f, kLo = -200.0f, kHi = 2000.0f;
			CPopulation::PedDensityMultiplier = 0.0f;
			CCarCtrl::CarDensityMultiplier = 0.0f;
			CWorld::ClearPedsFromArea(-kWorld, -kWorld, kLo, kWorld, kWorld, kHi);
			const float x0 = a_keep.x - kKeep, x1 = a_keep.x + kKeep, y0 = a_keep.y - kKeep, y1 = a_keep.y + kKeep;
			CWorld::ClearCarsFromArea(-kWorld, -kWorld, kLo, x0, kWorld, kHi);  // west of CJ
			CWorld::ClearCarsFromArea(x1, -kWorld, kLo, kWorld, kWorld, kHi);   // east
			CWorld::ClearCarsFromArea(x0, -kWorld, kLo, x1, y0, kHi);          // south
			CWorld::ClearCarsFromArea(x0, y1, kLo, x1, kWorld, kHi);           // north
		}

		// CJ's vehicle just brought into another dimension (or back): held still where it was put
		// until Minecraft's blocks under it are GTA collision (they come a moment after Minecraft's
		// player arrives), so it doesn't fall through the world.
		struct VehicleHold
		{
			CVehicle* vehicle = nullptr;
			CVector   at;
			float     time = 0.0f;   // held this long
			float     solid = 0.0f;  // blocks under it this long
		} hold;
		constexpr float kHoldMax = 20.0f;   // seconds: let go anyway (nothing under it at all)
		constexpr float kHoldSettle = 0.5f;  // seconds with blocks under it before letting go

		// CJ's vehicle, through a portal: brought to where Minecraft's player came out. For a moment
		// after the dimension changes Minecraft may still report where its player went in (the
		// vehicle's own spot: its player rides along with it), so it waits until that has moved off.
		CVehicle*       bringing = nullptr;
		CVector         bringFrom;
		float           bringTime = 0.0f;
		constexpr float kBringWait = 3.0f;    // seconds: an exit that close to the entrance (near the map's centre) is taken then
		constexpr float kBringMoved = 8.0f;   // blocks from the vehicle: Minecraft's player has come out

		void BringVehicle(CPlayerPed* a_player, const Vec3* a_mcFeet, float a_delta)
		{
			if (!bringing) {
				return;
			}
			if (!a_player->bInVehicle || a_player->m_pVehicle != bringing) {
				bringing = nullptr;
				return;
			}
			bringTime += a_delta;
			if (!a_mcFeet) {
				return;
			}
			const Vec3     g = McToGta(a_mcFeet->x, a_mcFeet->y, a_mcFeet->z);
			const CVector& p = bringing->GetPosition();
			const float    dx = float(g.x) - p.x, dy = float(g.y) - p.y, dz = float(g.z) - p.z;
			if (dx * dx + dy * dy + dz * dz < kBringMoved * kBringMoved && bringTime < kBringWait) {
				// Still where it went in (GTA's world is already hidden under it): kept still meanwhile.
				bringing->SetPosn(bringFrom);
				bringing->m_vecMoveSpeed = CVector(0.0f, 0.0f, 0.0f);
				bringing->m_vecTurnSpeed = CVector(0.0f, 0.0f, 0.0f);
				return;
			}
			bringing->Teleport(CVector(float(g.x), float(g.y), float(g.z) + 1.0f), false);
			bringing->m_vecMoveSpeed = CVector(0.0f, 0.0f, 0.0f);
			bringing->m_vecTurnSpeed = CVector(0.0f, 0.0f, 0.0f);
			hold = { bringing, bringing->GetPosition(), 0.0f, 0.0f };
			Log("away: CJ's vehicle brought along to %.1f %.1f %.1f after %.2f s", g.x, g.y, g.z, bringTime);
			bringing = nullptr;
		}

		void HoldVehicle(CPlayerPed* a_player, float a_delta)
		{
			if (!hold.vehicle) {
				return;
			}
			if (!a_player->bInVehicle || a_player->m_pVehicle != hold.vehicle || hold.time > kHoldMax) {
				Log("away: vehicle let go after %.1f s (%s)", hold.time, hold.time > kHoldMax ? "nothing under it" : "CJ left it");
				hold.vehicle = nullptr;
				return;
			}
			hold.time += a_delta;
			const Vec3 mc = GtaToMc(hold.at.x, hold.at.y, hold.at.z);
			bool       under = false;
			for (int k = 0; k <= 4 && !under; ++k) {
				for (int dx = -1; dx <= 1 && !under; ++dx) {
					for (int dz = -1; dz <= 1 && !under; ++dz) {
						under = Dig::SolidAt(std::int32_t(std::floor(mc.x)) + dx, std::int32_t(std::floor(mc.y)) - k, std::int32_t(std::floor(mc.z)) + dz);
					}
				}
			}
			hold.solid = under ? hold.solid + a_delta : 0.0f;
			if (hold.solid >= kHoldSettle) {
				// Never inside them: up until its box (about 5x5 blocks, 2 high) is in the open.
				const std::int32_t bx = std::int32_t(std::floor(mc.x)), bz = std::int32_t(std::floor(mc.z));
				std::int32_t       by = std::int32_t(std::floor(mc.y));
				int                lifted = 0;
				auto               blocked = [&](std::int32_t a_y) {
					for (int dy = 0; dy <= 1; ++dy) {
						for (int dx = -2; dx <= 2; ++dx) {
							for (int dz = -2; dz <= 2; ++dz) {
								if (Dig::SolidAt(bx + dx, a_y + dy, bz + dz)) {
									return true;
								}
							}
						}
					}
					return false;
				};
				while (lifted < 12 && blocked(by)) {
					++by;
					++lifted;
				}
				if (lifted > 0) {
					hold.vehicle->SetPosn(CVector(hold.at.x, hold.at.y, hold.at.z + float(lifted)));
				}
				Log("away: vehicle let go after %.1f s: Minecraft's blocks are under it (lifted %d out of them)", hold.time, lifted);
				hold.vehicle = nullptr;
				return;
			}
			hold.vehicle->SetPosn(hold.at);
			hold.vehicle->m_vecMoveSpeed = CVector(0.0f, 0.0f, 0.0f);
			hold.vehicle->m_vecTurnSpeed = CVector(0.0f, 0.0f, 0.0f);
		}

		void Enter(CPlayerPed* a_player)
		{
			savedPedDensity = CPopulation::PedDensityMultiplier;
			savedCarDensity = CCarCtrl::CarDensityMultiplier;
			active = true;
			Sweep();
			ClearPopulation(a_player->GetPosition());
			if (CWanted* wanted = a_player->GetWanted()) {
				wanted->CheatWantedLevel(0);  // no police where the police can't go
			}
			sweepTimer = kSweepSeconds;
			Log("away: GTA's world hidden (%zu buildings and objects)", hidden.size());
		}

		void Leave(const Vec3* a_mcFeet)
		{
			std::size_t restored = 0;
			for (const auto& [entity, was] : hidden) {
				// Only if GTA still has it: a building streamed out meanwhile is gone (its pool slot
				// free, or holding another model).
				if (StillThere(entity, was)) {
					entity->bIsVisible = was.visible;
					entity->bUsesCollision = was.collision;
					++restored;
				}
			}
			hidden.clear();
			active = false;
			CPopulation::PedDensityMultiplier = savedPedDensity;
			CCarCtrl::CarDensityMultiplier = savedCarDensity;
			if (a_mcFeet) {
				const Vec3    g = McToGta(a_mcFeet->x, a_mcFeet->y, a_mcFeet->z);
				const CVector at(float(g.x), float(g.y), float(g.z));
				CStreaming::LoadScene(&at);  // the world where Minecraft's player came out, at once
			}
			Log("away: GTA's world back (%zu restored)", restored);
		}

		// The dimension's sky and light instead of GTA's time of day.
		void Colours(std::uint32_t a_dimension)
		{
			auto& c = CTimeCycle::m_CurrentColours;
			const bool  nether = a_dimension == proto::kDimNether;
			const short top[3] = { short(nether ? 51 : 14), short(nether ? 8 : 8), short(nether ? 8 : 22) };
			const short bottom[3] = { short(nether ? 80 : 24), short(nether ? 18 : 14), short(nether ? 12 : 34) };
			c.m_nSkyTopRed = top[0], c.m_nSkyTopGreen = top[1], c.m_nSkyTopBlue = top[2];
			c.m_nSkyBottomRed = bottom[0], c.m_nSkyBottomGreen = bottom[1], c.m_nSkyBottomBlue = bottom[2];
			const float amb[3] = { nether ? 0.42f : 0.30f, nether ? 0.30f : 0.27f, nether ? 0.25f : 0.36f };
			c.m_fAmbientRed = amb[0], c.m_fAmbientGreen = amb[1], c.m_fAmbientBlue = amb[2];
			c.m_fAmbientRed_Obj = amb[0], c.m_fAmbientGreen_Obj = amb[1], c.m_fAmbientBlue_Obj = amb[2];
			c.m_fDirectionalRed = c.m_fDirectionalGreen = c.m_fDirectionalBlue = 0.1f;
			c.m_fCloudAlpha = 0.0f;
			c.m_nShadowStrength = c.m_nLightShadowStrength = c.m_nPoleShadowStrength = 0;
			c.m_fFogStart = 40.0f;
			c.m_fFarClip = 300.0f;
		}

		// CJ's vehicle in one of Minecraft's portals: Minecraft's player goes through, the vehicle
		// follows when Minecraft has arrived (Update's dimension change).
		void VehiclePortals(CPlayerPed* a_player, float a_delta)
		{
			CVehicle* vehicle = a_player->bInVehicle ? a_player->m_pVehicle : nullptr;
			CColModel* col = vehicle ? vehicle->GetColModel() : nullptr;
			if (!col || !vehicle->m_matrix) {
				portalTime = 0.0f;
				portalArmed = true;
				return;
			}
			// The blocks under the vehicle's box (GTA -> Minecraft: x, z up -> y, -y -> z).
			const CMatrix& m = *vehicle->m_matrix;
			const CVector& lo = col->m_boundBox.m_vecMin;
			const CVector& hi = col->m_boundBox.m_vecMax;
			float mn[3] = { FLT_MAX, FLT_MAX, FLT_MAX }, mx[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
			for (int i = 0; i < 8; ++i) {
				const CVector corner((i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z);
				const CVector w = m * corner;
				const Vec3    mc = GtaToMc(w.x, w.y, w.z);
				const float   p[3] = { float(mc.x), float(mc.y), float(mc.z) };
				for (int k = 0; k < 3; ++k) {
					mn[k] = std::min(mn[k], p[k]);
					mx[k] = std::max(mx[k], p[k]);
				}
			}
			std::uint8_t kind = proto::kHazardNone;
			std::int32_t at[3]{};
			for (int x = int(std::floor(mn[0])); x <= int(std::floor(mx[0])) && kind == proto::kHazardNone; ++x) {
				for (int y = int(std::floor(mn[1])); y <= int(std::floor(mx[1])) && kind == proto::kHazardNone; ++y) {
					for (int z = int(std::floor(mn[2])); z <= int(std::floor(mx[2])); ++z) {
						const auto h = BlockLights::HazardAt(x, y, z);
						if (h == proto::kHazardNetherPortal || h == proto::kHazardEndPortal) {
							kind = h;
							at[0] = x, at[1] = y, at[2] = z;
							break;
						}
					}
				}
			}
			if (kind == proto::kHazardNone) {
				portalTime = 0.0f;
				portalArmed = true;
				return;
			}
			portalTime += a_delta;
			// Nether portals take a moment (as for a player standing in one); the End's at once.
			if (!portalArmed || (kind == proto::kHazardNetherPortal && portalTime < kPortalSeconds) || ::GetTickCount() - lastPortalSend < 1000) {
				return;
			}
			lastPortalSend = ::GetTickCount();
			Link::Get().PushInput(proto::kInEnterPortal, kind, at[0], at[1], at[2]);
			Log("away: CJ's vehicle in a %s portal at %d %d %d", kind == proto::kHazardNetherPortal ? "nether" : "end", at[0], at[1], at[2]);
		}
	}

	void Install()
	{
		waterHook = safetyhook::create_inline(reinterpret_cast<void*>(0x6EF650), reinterpret_cast<void*>(&RenderWater));
		cloudsHook = safetyhook::create_inline(reinterpret_cast<void*>(0x713950), reinterpret_cast<void*>(&RenderClouds));
		cloudsBottomHook = safetyhook::create_inline(reinterpret_cast<void*>(0x7154B0), reinterpret_cast<void*>(&RenderCloudsBottom));
		volumetricHook = safetyhook::create_inline(reinterpret_cast<void*>(0x716380), reinterpret_cast<void*>(&RenderVolumetricClouds));
		sunHook = safetyhook::create_inline(reinterpret_cast<void*>(0x6FC5A0), reinterpret_cast<void*>(&DoSunAndMoon));
		Log("away: hooks water %s, clouds %s %s %s, sun %s", waterHook ? "ok" : "FAILED", cloudsHook ? "ok" : "FAILED", cloudsBottomHook ? "ok" : "FAILED",
			volumetricHook ? "ok" : "FAILED", sunHook ? "ok" : "FAILED");
	}

	bool Active()
	{
		return active.load(std::memory_order_relaxed);
	}

	bool Update(CPlayerPed* a_player, std::uint32_t a_dimension, const Vec3* a_mcFeet, float a_delta)
	{
		const bool changed = a_dimension != dimension;
		if (changed) {
			Log("away: Minecraft's player went from dimension %u to %u", dimension, a_dimension);
			const bool wasAway = dimension != proto::kDimMirror;
			dimension = a_dimension;
			if (dimension != proto::kDimMirror && !wasAway) {
				Enter(a_player);
			} else if (dimension == proto::kDimMirror && wasAway) {
				Leave(a_mcFeet);
			}
			// CJ on foot follows Minecraft's player anyway (the puppet); his vehicle is brought along
			// once Minecraft says where its player came out (BringVehicle).
			bringing = a_player->bInVehicle && a_player->m_pVehicle ? a_player->m_pVehicle : nullptr;
			bringFrom = bringing ? bringing->GetPosition() : CVector(0.0f, 0.0f, 0.0f);
			bringTime = 0.0f;
			portalArmed = false;
			portalTime = 0.0f;
		}
		BringVehicle(a_player, a_mcFeet, a_delta);
		HoldVehicle(a_player, a_delta);
		VehiclePortals(a_player, a_delta);
		// Minecraft's own light for its blocks there (its dimension's ambient light; the End's lightmap
		// is forced bright, about this much).
		St().mcAmbient = !Active() ? -1.0f : dimension == proto::kDimEnd ? 0.35f : 0.1f;
		if (!Active()) {
			return changed;
		}
		Colours(dimension);
		CPopulation::PedDensityMultiplier = 0.0f;  // scripts set it again now and then
		CCarCtrl::CarDensityMultiplier = 0.0f;
		sweepTimer -= a_delta;
		if (sweepTimer <= 0.0f) {
			sweepTimer = kSweepSeconds;
			Sweep();
		}
		return changed;
	}

	void GroundQuery(std::int32_t a_x, std::int32_t a_z)
	{
		const CVector at(float(a_x) + 0.5f, -(float(a_z) + 0.5f), 0.0f);
		if (std::fabs(at.x) > kMapEdge || std::fabs(at.y) > kMapEdge) {
			// Off GTA's map: nothing to stream there (asking GTA to load it is asking for trouble).
			Link::Get().PushInput(proto::kInGround, 0, a_x, a_z, proto::kNoGround);
			Log("away: GTA's ground at Minecraft column %d %d: off the map", a_x, a_z);
			return;
		}
		CPlayerPed*   player = FindPlayerPed(-1);
		const CVector cj = player ? player->GetPosition() : at;
		const float   dx = cj.x - at.x, dy = cj.y - at.y;
		if (dx * dx + dy * dy > kQueryNear * kQueryNear) {
			CStreaming::LoadSceneCollision(&at);  // GTA's collision and buildings there, now
		}
		// Hidden buildings there count for the moment (the player is away), Minecraft's blocks never.
		std::vector<std::pair<CEntity*, bool>> changed;
		auto* buildings = CPools::ms_pBuildingPool;
		for (int i = 0; buildings && i < buildings->m_nSize; ++i) {
			CBuilding* b = buildings->GetAt(i);
			if (!b) {
				continue;
			}
			const bool block = Dig::IsBlockBody(b);
			const auto it = hidden.find(b);
			const CVector& p = b->GetPosition();
			const float    bx = p.x - at.x, by = p.y - at.y;
			const bool     close = bx * bx + by * by < kQueryReveal * kQueryReveal;  // big buildings' origins are far from their edges
			const bool     want = !block && (it != hidden.end() && close ? it->second.collision : bool(b->bUsesCollision));
			if (bool(b->bUsesCollision) != want) {
				changed.emplace_back(b, bool(b->bUsesCollision));
				b->bUsesCollision = want;
			}
		}
		bool     found = false;
		CEntity* hit = nullptr;
		float    top = CWorld::FindGroundZFor3DCoord(at.x, at.y, 1000.0f, &found, &hit);
		for (const auto& [e, was] : changed) {
			e->bUsesCollision = was;
		}
		float water = 0.0f;
		if (CWaterLevel::GetWaterLevelNoWaves(at.x, at.y, found ? top : 0.0f, &water) && (!found || water > top)) {
			top = water;
			found = true;
		}
		const std::int32_t answer = found ? std::int32_t(std::lround(top * 100.0f)) : proto::kNoGround;
		Link::Get().PushInput(proto::kInGround, 0, a_x, a_z, answer);
		Log("away: GTA's ground at Minecraft column %d %d: %s %.2f", a_x, a_z, found ? "found" : "none", found ? top : 0.0f);
	}
}
