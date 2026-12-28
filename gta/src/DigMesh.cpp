// Dug blocks cut out of what GTA draws (SkyCraft's DigMesh.cpp). Skyrim's meshes are cut triangle by
// triangle; GTA's are drawn by RenderWare's own pipelines (day/night vertex colours, environment
// maps), so they're left alone and what they leave in the dug blocks is taken out of the frame
// instead, with the stencil buffer:
//  - while GTA draws a building next to dug blocks, its pixels are marked (stencil bit 0x80);
//  - before Minecraft's blocks are drawn, the dug blocks (merged into boxes) are drawn as shadow
//    volumes are, without colour or depth: their back faces add one where they're behind what's
//    on screen, their front faces take one away (counted in stencil bits 0x07), so a pixel ends up
//    non-zero exactly where what's on screen lies inside a dug block (the camera may be inside one);
//  - where both are set, the depth goes back to the far plane, and Minecraft's walls and floor of
//    the hole draw over what GTA had there. Then the bits are cleared for the next frame.
// It costs the same however much is dug. Nothing of the device is changed behind RenderWare's back
// while it draws (it keeps its own copy of the device's states and skips setting what it believes
// is already set): only the stencil states around a building, put back right after it.
#include "Dig.h"

#include "safetyhook.hpp"

#include <bit>
#include <d3d9.h>

#include "plugin.h"
#include "CColModel.h"
#include "CEntity.h"
#include "CCamera.h"
#include "CCarCtrl.h"
#include "CGame.h"
#include "CModelInfo.h"
#include "CObject.h"
#include "CPed.h"
#include "CPools.h"
#include "CRenderer.h"
#include "CTimer.h"
#include "CVehicle.h"
#include "game_sa/common.h"

namespace gtacraft::Dig
{
	namespace
	{
		constexpr DWORD kBuildingBit = 0x80;
		constexpr DWORD kCountBits = 0x07;
		constexpr DWORD kHoleColour = D3DCOLOR_XRGB(24, 20, 16);  // a fresh hole before its walls arrive
		constexpr float kBoxMargin = 0.02f;  // blocks: the boxes reach past the ground lying on their tops
		constexpr float kBoxDepthBias = -3.0e-6f;  // depth units
		constexpr float kMarkDepthBias = -2.0e-5f;  // buildings drawn again to mark them: towards the camera
		constexpr float kMarkSlopeBias = 0.0f;  // none: at grazing angles it would reach in front of cars and peds
		constexpr float kEraseRange = 96.0f;  // blocks around the player whose digging is taken out
		constexpr float kRailsReach = 30.0f;  // blocks from a hole where traffic drives on physics

		safetyhook::InlineHook renderHook;

		struct Touch
		{
			std::uint64_t generation{ 0 };
			int           modelIndex{ -1 };
			CVector       position;
			bool          touches{ false };
			DWORD         usedFrame{ 0 };
		};
		std::unordered_map<const CEntity*, Touch> touches;
		DWORD                                     frame = 0;
		bool                                      enabled = true;
		bool                                      fadingPass = false;  // GTA is drawing what fades in
		std::vector<CEntity*>                     touchedThisFrame;  // buildings next to digging GTA drew
		std::vector<CEntity*>                     fadeTouched;       // ...and in its pass over what fades in
		unsigned int                              touchedFrame = 0;  // CTimer::m_FrameCounter of that list
		// What happened over the last few seconds (GtaCraft.log), for chasing flicker.
		struct Stats
		{
			unsigned frames, erased, skippedFade, overflow, boxesRebuilt, maxTouched;
		} stats{};
		IDirect3DStateBlock9*                     eraseState = nullptr;  // released before a device reset

		std::vector<Clip::Box> boxes;  // the dug blocks near the player, merged
		bool                   cameraUnder = false;  // this frame's camera is down in a hole (under its opening)
		std::uint64_t          boxesGeneration = ~0ull;
		std::uint64_t          boxesGround = ~0ull;  // GroundGeneration they were made with
		Vec3                   boxesCentre;

		// The entity's world box (Minecraft coords) from its col model's bounds and what it draws.
		bool WorldBox(CEntity* a_entity, float a_lo[3], float a_hi[3])
		{
			auto* info = a_entity->m_nModelIndex >= 0 ? CModelInfo::ms_modelInfoPtrs[a_entity->m_nModelIndex] : nullptr;
			auto* col = info ? info->m_pColModel : nullptr;
			auto* rw = a_entity->m_pRwObject;
			auto* atomic = rw && rw->type == rpATOMIC ? reinterpret_cast<RpAtomic*>(rw) : nullptr;
			auto* geometry = atomic ? atomic->geometry : nullptr;
			if (!col && !(geometry && geometry->numMorphTargets > 0)) {
				return false;
			}
			float m[12];
			if (a_entity->m_matrix) {
				const CMatrix& x = *a_entity->m_matrix;
				const float    xf[12] = { x.right.x, x.right.y, x.right.z, x.up.x, x.up.y, x.up.z, x.at.x, x.at.y, x.at.z, x.pos.x, x.pos.y, x.pos.z };
				std::memcpy(m, xf, sizeof(m));
			} else {
				const auto& p = a_entity->m_placement;
				const float c = std::cos(p.m_fHeading), s = std::sin(p.m_fHeading);
				const float xf[12] = { c, s, 0.0f, -s, c, 0.0f, 0.0f, 0.0f, 1.0f, p.m_vPosn.x, p.m_vPosn.y, p.m_vPosn.z };
				std::memcpy(m, xf, sizeof(m));
			}
			for (int k = 0; k < 3; ++k) {
				a_lo[k] = FLT_MAX;
				a_hi[k] = -FLT_MAX;
			}
			auto grow = [&](float a_x, float a_y, float a_z, float a_r) {
				float g[3];
				for (int k = 0; k < 3; ++k) {
					g[k] = m[k] * a_x + m[3 + k] * a_y + m[6 + k] * a_z + m[9 + k];
				}
				const float mc[3] = { g[0], g[2], -g[1] };
				for (int k = 0; k < 3; ++k) {
					a_lo[k] = std::min(a_lo[k], mc[k] - a_r);
					a_hi[k] = std::max(a_hi[k], mc[k] + a_r);
				}
			};
			if (col) {
				const auto& bb = col->m_boundBox;
				for (int i = 0; i < 8; ++i) {
					grow((i & 1) ? bb.m_vecMax.x : bb.m_vecMin.x, (i & 2) ? bb.m_vecMax.y : bb.m_vecMin.y, (i & 4) ? bb.m_vecMax.z : bb.m_vecMin.z, 0.0f);
				}
			}
			// What's drawn can reach past the collision (foundations, kerbs, skirts under the ground).
			if (geometry && geometry->numMorphTargets > 0) {
				const RwSphere& sphere = geometry->morphTarget[0].boundingSphere;
				grow(sphere.center.x, sphere.center.y, sphere.center.z, sphere.radius);
			}
			for (int k = 0; k < 3; ++k) {
				if (!std::isfinite(a_lo[k]) || !std::isfinite(a_hi[k]) || a_hi[k] - a_lo[k] > 4000.0f) {
					return false;
				}
			}
			return true;
		}

		// Whether any dug block is near the entity (worked out again when the digging changes).
		bool Touches(CEntity* a_entity)
		{
			auto&       t = touches[a_entity];
			const auto  gen = Generation();
			const auto& pos = a_entity->GetPosition();
			if (t.generation != gen || t.modelIndex != a_entity->m_nModelIndex || t.position.x != pos.x || t.position.y != pos.y || t.position.z != pos.z) {
				t.generation = gen;
				t.modelIndex = a_entity->m_nModelIndex;
				t.position = pos;
				t.touches = false;
				float lo[3], hi[3];
				if (WorldBox(a_entity, lo, hi)) {
					for (int k = 0; k < 3; ++k) {
						lo[k] -= 1.0f;
						hi[k] += 1.0f;
					}
					std::vector<Clip::Cube> cubes;
					Collect(lo, hi, cubes);
					t.touches = !cubes.empty();
				}
			}
			t.usedFrame = frame;
			return t.touches;
		}

		// GTA draws a building without bBackfaceCulled from both sides (RenderOneNonRoad sets
		// rwCULLMODECULLNONE for it): the land and roads, seen from under them in a hole, covered the
		// hole's opening with their undersides, and taking those out left the hole's colour where the
		// sky and the town behind them should be. From down in a hole, the buildings next to it draw
		// one-sided (through RenderWare, which keeps its own copy of the state).
		void RenderOneSided(CEntity* a_entity)
		{
			if (!cameraUnder || a_entity->bBackfaceCulled) {
				renderHook.thiscall<void>(a_entity);
				return;
			}
			void* before = nullptr;
			RwRenderStateGet(rwRENDERSTATECULLMODE, &before);
			RwRenderStateSet(rwRENDERSTATECULLMODE, reinterpret_cast<void*>(rwCULLMODECULLBACK));
			renderHook.thiscall<void>(a_entity);
			RwRenderStateSet(rwRENDERSTATECULLMODE, before);
		}

		void __fastcall Render(CEntity* a_entity, void*)
		{
			auto* device = static_cast<IDirect3DDevice9*>(RwD3D9GetCurrentD3DDevice());
			if (!enabled || !Any() || !device || a_entity->m_nType != ENTITY_TYPE_BUILDING || !Touches(a_entity)) {
				renderHook.thiscall<void>(a_entity);
				return;
			}
			// Fading in (just streamed in): it would be drawn after the holes are cut, over them. It
			// shows once it's in for good; its low-detail model stands there till then.
			// Drawn as GTA would; its pixels are marked afterwards (EraseDug, or EraseFaded for what GTA
			// draws in its pass over things fading in and see-through, after Minecraft's blocks).
			RenderOneSided(a_entity);
			// A new frame: last one's lists go (their buildings may be gone since).
			if (touchedFrame != CTimer::m_FrameCounter) {
				touchedFrame = CTimer::m_FrameCounter;
				touchedThisFrame.clear();
				fadeTouched.clear();
			}
			auto& list = fadingPass ? fadeTouched : touchedThisFrame;
			if (fadingPass) {
				++stats.skippedFade;
			}
			if (list.size() < 512) {
				list.push_back(a_entity);
			} else {
				++stats.overflow;
			}
		}

		// A ped, car or object near a dug block.
		bool InHole(CEntity* a_entity)
		{
			if (!a_entity || !a_entity->m_pRwObject || !a_entity->bIsVisible || a_entity->m_nAreaCode != CGame::currArea) {
				return false;
			}
			const CVector& p = a_entity->GetPosition();
			const float    mc[3] = { p.x, p.z, -p.y };
			constexpr float r = 3.0f;
			for (const auto& b : boxes) {
				if (mc[0] + r > b.lo[0] && mc[0] - r < b.hi[0] && mc[1] + r > b.lo[1] && mc[1] - r < b.hi[1] && mc[2] + r > b.lo[2] && mc[2] - r < b.hi[2]) {
					return true;
				}
			}
			return false;
		}

		// The peds (but the player), cars and objects near a dug block.
		template <class F>
		void ForEachInHole(F&& a_do)
		{
			if (boxes.empty()) {
				return;
			}
			auto* player = FindPlayerPed(-1);
			if (auto* pool = CPools::ms_pPedPool) {
				for (int i = 0; i < pool->m_nSize; ++i) {
					CPed* ped = pool->GetAt(i);
					if (ped && ped != player && InHole(ped)) {
						a_do(ped);
					}
				}
			}
			if (auto* pool = CPools::ms_pVehiclePool) {
				for (int i = 0; i < pool->m_nSize; ++i) {
					CVehicle* vehicle = pool->GetAt(i);
					if (vehicle && InHole(vehicle)) {
						a_do(vehicle);
					}
				}
			}
			if (auto* pool = CPools::ms_pObjectPool) {
				for (int i = 0; i < pool->m_nSize; ++i) {
					CObject* object = pool->GetAt(i);
					if (object && InHole(object)) {
						a_do(object);
					}
				}
			}
		}

		// The buildings next to digging GTA drew this frame are drawn again without colour, where
		// their depth is exactly what's on screen (so where they're what's seen, not a car or a ped
		// or a shadow in front of them), setting the building bit. Only states RenderWare never sets
		// itself are changed (colour writes, depth function, stencil), and put back after.
		void MarkBuildings(IDirect3DDevice9* a_device, const std::vector<CEntity*>& a_entities)
		{
			static constexpr D3DRENDERSTATETYPE kStates[] = { D3DRS_COLORWRITEENABLE, D3DRS_ZWRITEENABLE, D3DRS_ZFUNC, D3DRS_DEPTHBIAS, D3DRS_SLOPESCALEDEPTHBIAS, D3DRS_STENCILENABLE, D3DRS_STENCILFUNC, D3DRS_STENCILREF,
				D3DRS_STENCILMASK, D3DRS_STENCILWRITEMASK, D3DRS_STENCILPASS, D3DRS_STENCILFAIL, D3DRS_STENCILZFAIL, D3DRS_TWOSIDEDSTENCILMODE };
			DWORD saved[std::size(kStates)];
			for (std::size_t i = 0; i < std::size(kStates); ++i) {
				a_device->GetRenderState(kStates[i], &saved[i]);
			}
			// The stencil from zero: GTA's own use of it (shadows) left its counts there.
			a_device->Clear(0, nullptr, D3DCLEAR_STENCIL, 0, 1.0f, 0);
			a_device->SetRenderState(D3DRS_COLORWRITEENABLE, 0);
			a_device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);  // marking only: the depth on screen stays
			// Where they're at about the depth on screen: exactly, for what drew its depth; within a hair,
			// for what's laid over the ground without writing its own (gravel, road markings): GTA's
			// decals lie a fraction above the ground under them, and "exactly" there would hold on
			// some pixels and frames and not others.
			a_device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
			const float markBias = kMarkDepthBias, markSlope = kMarkSlopeBias;
			a_device->SetRenderState(D3DRS_DEPTHBIAS, std::bit_cast<DWORD>(markBias));
			a_device->SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS, std::bit_cast<DWORD>(markSlope));
			a_device->SetRenderState(D3DRS_STENCILENABLE, TRUE);
			a_device->SetRenderState(D3DRS_TWOSIDEDSTENCILMODE, FALSE);
			a_device->SetRenderState(D3DRS_STENCILFUNC, D3DCMP_ALWAYS);
			a_device->SetRenderState(D3DRS_STENCILREF, kBuildingBit);
			a_device->SetRenderState(D3DRS_STENCILMASK, 0xFFFFFFFF);
			a_device->SetRenderState(D3DRS_STENCILWRITEMASK, kBuildingBit);
			a_device->SetRenderState(D3DRS_STENCILPASS, D3DSTENCILOP_REPLACE);
			a_device->SetRenderState(D3DRS_STENCILFAIL, D3DSTENCILOP_KEEP);
			a_device->SetRenderState(D3DRS_STENCILZFAIL, D3DSTENCILOP_KEEP);
			for (CEntity* entity : a_entities) {
				RenderOneSided(entity);  // as it was drawn
			}
			// Then the peds, cars and objects in holes, where they're exactly what's on screen, take the
			// bit away again: what's of them on screen stays. (Taken out with the ground in front of
			// them and drawn again after, they were lost to the floor of the hole drawn next, wherever
			// GTA had drawn ground over them: everywhere but under its see-through power lines.)
			const float noBias = 0.0f;
			a_device->SetRenderState(D3DRS_ZFUNC, D3DCMP_EQUAL);
			a_device->SetRenderState(D3DRS_DEPTHBIAS, std::bit_cast<DWORD>(noBias));
			a_device->SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS, std::bit_cast<DWORD>(noBias));
			a_device->SetRenderState(D3DRS_STENCILREF, 0);
			ForEachInHole([](CEntity* a_entity) { CRenderer::RenderOneNonRoad(a_entity); });
			for (std::size_t i = 0; i < std::size(kStates); ++i) {
				a_device->SetRenderState(kStates[i], saved[i]);
			}
		}

		struct PosVertex
		{
			float x, y, z;
		};
		struct ScreenVertex
		{
			float x, y, z, rhw;
		};

		void FullScreen(IDirect3DDevice9* a_device, float a_z)
		{
			D3DVIEWPORT9 vp{};
			a_device->GetViewport(&vp);
			const float  x0 = float(vp.X) - 0.5f, y0 = float(vp.Y) - 0.5f, x1 = x0 + float(vp.Width), y1 = y0 + float(vp.Height);
			const ScreenVertex quad[4] = { { x0, y0, a_z, 1.0f }, { x1, y0, a_z, 1.0f }, { x0, y1, a_z, 1.0f }, { x1, y1, a_z, 1.0f } };
			a_device->SetFVF(D3DFVF_XYZRHW);
			a_device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(ScreenVertex));
		}
	}

	namespace
	{
		bool EraseFor(IDirect3DDevice9* a_device, std::vector<CEntity*>& a_entities);
	}

	bool EraseDug(IDirect3DDevice9* a_device)
	{
		++stats.frames;
		stats.maxTouched = std::max<unsigned>(stats.maxTouched, unsigned(touchedThisFrame.size()));
		// (A copy: the list stays for the second time round, EraseFaded.)
		std::vector<CEntity*> list = touchedThisFrame;
		const bool            erased = EraseFor(a_device, list);
		stats.erased += erased ? 1 : 0;
		return erased;
	}

	void ClearStencil(IDirect3DDevice9* a_device)
	{
		IDirect3DSurface9* depth = nullptr;
		if (!a_device || FAILED(a_device->GetDepthStencilSurface(&depth)) || !depth) {
			return;
		}
		D3DSURFACE_DESC desc{};
		depth->GetDesc(&desc);
		depth->Release();
		if (desc.Format != D3DFMT_D24S8 && desc.Format != D3DFMT_D24X4S4 && desc.Format != D3DFMT_D15S1 && desc.Format != D3DFMT_D24FS8) {
			return;
		}
		// The whole surface, whatever viewport is set.
		D3DVIEWPORT9 saved{};
		a_device->GetViewport(&saved);
		const D3DVIEWPORT9 full{ 0, 0, desc.Width, desc.Height, 0.0f, 1.0f };
		a_device->SetViewport(&full);
		a_device->Clear(0, nullptr, D3DCLEAR_STENCIL, 0, 1.0f, 0);
		a_device->SetViewport(&saved);
	}

	bool EraseFaded(IDirect3DDevice9* a_device)
	{
		// What GTA drew after the first time round (what fades in or is see-through, shadows and
		// scorch marks) lies over all of them: every building next to digging is marked again.
		std::vector<CEntity*> list = touchedThisFrame;
		list.insert(list.end(), fadeTouched.begin(), fadeTouched.end());
		touchedThisFrame.clear();
		fadeTouched.clear();
		return EraseFor(a_device, list);
	}

	namespace
	{
	bool EraseFor(IDirect3DDevice9* a_device, std::vector<CEntity*>& a_entities)
	{
		struct Done
		{
			std::vector<CEntity*>& list;
			~Done() { list.clear(); }
		} done{ a_entities };
		if (a_entities.empty() || !enabled || !Any() || boxes.empty()) {
			return false;
		}
		static bool checked = false;
		if (!std::exchange(checked, true)) {
			IDirect3DSurface9* depth = nullptr;
			D3DSURFACE_DESC    desc{};
			if (SUCCEEDED(a_device->GetDepthStencilSurface(&depth)) && depth) {
				depth->GetDesc(&desc);
				depth->Release();
			}
			const bool stencil = desc.Format == D3DFMT_D24S8 || desc.Format == D3DFMT_D24X4S4 || desc.Format == D3DFMT_D15S1 || desc.Format == D3DFMT_D24FS8;
			Log("dig: depth buffer format %d (%s): dug blocks %s", int(desc.Format), stencil ? "stencil" : "no stencil",
				stencil ? "are cut out of GTA's buildings" : "can't be cut out of GTA's buildings");
			if (!stencil) {
				enabled = false;
				return false;
			}
		}
		// The boxes as triangles, GTA world coordinates (MC (x, y, z) -> GTA (x, -z, y)).
		static std::vector<PosVertex> verts;
		verts.clear();
		verts.reserve(boxes.size() * 36);
		for (const auto& b : boxes) {
			// A margin up (the ground lying on a top goes) and the bottom raised as much (the ground
			// lying on a bottom stays: the top of the undug block under it); none sideways, where it
			// would take a sliver of the ground beside the hole.
			const float lo[3] = { b.lo[0], b.lo[1] + kBoxMargin, b.lo[2] };
			const float hi[3] = { b.hi[0], b.hi[1] + kBoxMargin, b.hi[2] };
			PosVertex c[8];
			for (int i = 0; i < 8; ++i) {
				const float x = (i & 1) ? hi[0] : lo[0], y = (i & 2) ? hi[1] : lo[1], z = (i & 4) ? hi[2] : lo[2];
				c[i] = { x, -z, y };
			}
			// Each face wound the same way seen from outside (which way doesn't matter: the two
			// passes count front and back faces with opposite signs either way round).
			static constexpr int kFaces[6][4] = { { 0, 2, 3, 1 }, { 4, 5, 7, 6 }, { 0, 1, 5, 4 }, { 2, 6, 7, 3 }, { 0, 4, 6, 2 }, { 1, 3, 7, 5 } };
			for (const auto& f : kFaces) {
				for (int k : { f[0], f[1], f[2], f[0], f[2], f[3] }) {
					verts.push_back(c[k]);
				}
			}
		}
		MarkBuildings(a_device, a_entities);
		// From here on our own states, all put back at the end.
		if (!eraseState && FAILED(a_device->CreateStateBlock(D3DSBT_ALL, &eraseState))) {
			return false;
		}
		auto* saved = eraseState;
		saved->Capture();
		D3DMATRIX identity{};
		identity._11 = identity._22 = identity._33 = identity._44 = 1.0f;
		a_device->SetTransform(D3DTS_WORLD, &identity);
		a_device->SetVertexShader(nullptr);
		a_device->SetPixelShader(nullptr);
		a_device->SetTexture(0, nullptr);
		a_device->SetRenderState(D3DRS_LIGHTING, FALSE);
		a_device->SetRenderState(D3DRS_FOGENABLE, FALSE);
		a_device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
		a_device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
		a_device->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
		a_device->SetRenderState(D3DRS_COLORWRITEENABLE, 0);
		a_device->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
		a_device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
		a_device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
		// The boxes a hair towards the camera: their tops lie just over the ground, which far away (or
		// from high up) the depth buffer can't always tell apart.
		const float bias = kBoxDepthBias;
		a_device->SetRenderState(D3DRS_DEPTHBIAS, std::bit_cast<DWORD>(bias));
		a_device->SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS, 0);
		a_device->SetRenderState(D3DRS_STENCILENABLE, TRUE);
		a_device->SetRenderState(D3DRS_TWOSIDEDSTENCILMODE, FALSE);
		a_device->SetRenderState(D3DRS_STENCILMASK, 0xFFFFFFFF);

		// 0. The counting bits from zero: GTA uses the stencil too now it has one (shadows), and
		// leaves its own counts in them.
		a_device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
		a_device->SetRenderState(D3DRS_STENCILFUNC, D3DCMP_ALWAYS);
		a_device->SetRenderState(D3DRS_STENCILWRITEMASK, kCountBits);
		a_device->SetRenderState(D3DRS_STENCILPASS, D3DSTENCILOP_ZERO);
		FullScreen(a_device, 0.0f);
		a_device->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);

		// 1. Count: faces behind what's on screen, front ones -1 and back ones +1 (or the other way).
		a_device->SetRenderState(D3DRS_STENCILFUNC, D3DCMP_ALWAYS);
		a_device->SetRenderState(D3DRS_STENCILWRITEMASK, kCountBits);
		a_device->SetRenderState(D3DRS_STENCILPASS, D3DSTENCILOP_KEEP);
		a_device->SetRenderState(D3DRS_STENCILFAIL, D3DSTENCILOP_KEEP);
		a_device->SetFVF(D3DFVF_XYZ);
		const UINT tris = UINT(verts.size() / 3);
		for (int pass = 0; pass < 2; ++pass) {
			a_device->SetRenderState(D3DRS_CULLMODE, pass == 0 ? D3DCULL_CW : D3DCULL_CCW);
			a_device->SetRenderState(D3DRS_STENCILZFAIL, pass == 0 ? D3DSTENCILOP_INCR : D3DSTENCILOP_DECR);
			for (UINT first = 0; first < tris; first += 20000) {
				a_device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, std::min(20000u, tris - first), verts.data() + first * 3, sizeof(PosVertex));
			}
		}
		a_device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);

		// 2. Only GTA's buildings next to digging go: the count is dropped wherever they weren't drawn
		// (a ped or a car standing in the hole stays).
		a_device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
		a_device->SetRenderState(D3DRS_STENCILFUNC, D3DCMP_EQUAL);
		a_device->SetRenderState(D3DRS_STENCILREF, 0);
		a_device->SetRenderState(D3DRS_STENCILMASK, kBuildingBit);
		a_device->SetRenderState(D3DRS_STENCILWRITEMASK, kCountBits);
		a_device->SetRenderState(D3DRS_STENCILPASS, D3DSTENCILOP_ZERO);
		FullScreen(a_device, 0.0f);

		// 3. Where it's left, the depth goes back to the far plane: the hole's walls draw over it. Until
		// Minecraft's walls of a fresh hole arrive (a few ticks), it shows as a dark hole, not as the
		// ground that was there.
		a_device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
		a_device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
		a_device->SetTexture(0, nullptr);
		a_device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
		a_device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TFACTOR);
		a_device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
		a_device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TFACTOR);
		a_device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
		a_device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
		a_device->SetRenderState(D3DRS_TEXTUREFACTOR, kHoleColour);
		a_device->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
		a_device->SetRenderState(D3DRS_ZFUNC, D3DCMP_ALWAYS);
		a_device->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
		a_device->SetRenderState(D3DRS_STENCILFUNC, D3DCMP_NOTEQUAL);
		a_device->SetRenderState(D3DRS_STENCILMASK, kCountBits);
		a_device->SetRenderState(D3DRS_STENCILWRITEMASK, 0);
		a_device->SetRenderState(D3DRS_STENCILPASS, D3DSTENCILOP_KEEP);
		FullScreen(a_device, 0.99999f);
		a_device->SetRenderState(D3DRS_COLORWRITEENABLE, 0);

		// 4. Our bits back to zero for the next frame.
		a_device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
		a_device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
		a_device->SetRenderState(D3DRS_STENCILFUNC, D3DCMP_ALWAYS);
		a_device->SetRenderState(D3DRS_STENCILWRITEMASK, kBuildingBit | kCountBits);
		a_device->SetRenderState(D3DRS_STENCILPASS, D3DSTENCILOP_ZERO);
		FullScreen(a_device, 0.0f);
		a_device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
		saved->Apply();
		return true;
	}
	}

	namespace
	{
		// CRenderer::SetupEntityVisibility (0x554230). GTA may cull what's below its ground (its
		// occluders, its own idea of the view): what's in a hole is never culled, so GTA draws it
		// itself too (and its lights, wheels and exhaust go on as for anything in view). RenderWare
		// still leaves out what's outside the view.
		safetyhook::InlineHook visibilityHook;

		int __cdecl SetupEntityVisibility(CEntity* a_entity, float& a_distance)
		{
			const int result = visibilityHook.ccall<int>(a_entity, &a_distance);
			constexpr int kVisible = 1, kCulled = 2;
			if (result != kCulled || boxes.empty() || !enabled || !a_entity) {
				return result;
			}
			const auto type = a_entity->m_nType;
			if ((type != ENTITY_TYPE_VEHICLE && type != ENTITY_TYPE_PED && type != ENTITY_TYPE_OBJECT) || !InHole(a_entity)) {
				return result;
			}
			const CVector& p = a_entity->GetPosition();
			const CVector& c = TheCamera.GetPosition();
			a_distance = std::sqrt((p.x - c.x) * (p.x - c.x) + (p.y - c.y) * (p.y - c.y) + (p.z - c.z) * (p.z - c.z));
			return kVisible;
		}

		// COcclusion::ProcessBeforeRendering (0x7201C0) picks GTA's occluders for the frame: invisible
		// boxes in hills, big buildings and under the ground, behind which nothing is drawn. From a
		// camera down in a hole one of them stands right beside it, its side over most of the screen,
		// and the whole town behind it went (sky and cars left, which it doesn't cull). With the camera
		// in or by a dug block there are none. (Run before each frame's rendering: also where the
		// frame's camera is told for RenderOneSided.)
		safetyhook::InlineHook occlusionHook;
		auto& numActiveOccluders = *reinterpret_cast<int*>(0xC73CC0);

		void __cdecl ProcessOccluders()
		{
			occlusionHook.ccall<void>();
			cameraUnder = false;
			if (boxes.empty() || !enabled) {
				return;
			}
			const CVector& c = TheCamera.GetPosition();
			const float    mc[3] = { c.x, c.z, -c.y };
			constexpr float r = 1.0f;
			for (const auto& b : boxes) {
				if (mc[0] + r > b.lo[0] && mc[0] - r < b.hi[0] && mc[1] + r > b.lo[1] && mc[1] - r < b.hi[1] && mc[2] + r > b.lo[2] && mc[2] - r < b.hi[2]) {
					numActiveOccluders = 0;
				}
				// Under the opening: inside the box, below the ground lying on its top.
				if (mc[0] > b.lo[0] && mc[0] < b.hi[0] && mc[2] > b.lo[2] && mc[2] < b.hi[2] && mc[1] > b.lo[1] && mc[1] < b.hi[1] + kBoxMargin) {
					cameraUnder = true;
				}
			}
		}
	}

	void RedrawInHoles()
	{
		// Peds, cars and objects near a dug block: the ground GTA drew over them (in front of them,
		// seen from above the hole) has just been taken out, so they're drawn again. Elsewhere they
		// land exactly where they already are.
		// With their depth written and tested (less or equal) on the device itself: what's set there
		// at this point can differ from what RenderWare believes is (so it wouldn't set it). Drawn
		// without their depth, what of them is in a hole was covered by the hole's floor drawn next:
		// cars partly in holes lost their wheels, cars wholly in them were gone.
		auto* device = static_cast<IDirect3DDevice9*>(RwD3D9GetCurrentD3DDevice());
		static constexpr D3DRENDERSTATETYPE kStates[] = { D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_ZFUNC, D3DRS_STENCILENABLE, D3DRS_COLORWRITEENABLE };
		static constexpr DWORD              kValues[] = { D3DZB_TRUE, TRUE, D3DCMP_LESSEQUAL, FALSE, 0xF };
		DWORD                               saved[std::size(kStates)]{};
		if (device) {
			for (std::size_t i = 0; i < std::size(kStates); ++i) {
				device->GetRenderState(kStates[i], &saved[i]);
				device->SetRenderState(kStates[i], kValues[i]);
			}
		}
		ForEachInHole([](CEntity* a_entity) { CRenderer::RenderOneNonRoad(a_entity); });
		if (device) {
			for (std::size_t i = 0; i < std::size(kStates); ++i) {
				device->SetRenderState(kStates[i], saved[i]);
			}
		}
	}

	// ---- a depth buffer with a stencil ------------------------------------------------------------
	// GTA (RenderWare) asks Direct3D for a depth buffer without a stencil (D16 here). One of 24 bits
	// with 8 bits of stencil (D24S8) is what the erasing above counts in: the
	// device is created (and reset, on a resolution change) with that instead.
	namespace
	{
		safetyhook::InlineHook createHook, createDeviceHook, resetHook, depthHook;

		// GTA asks for a 16-bit one (D16) on most cards; 24 and 32 bits without a stencil too.
		bool NoStencil(D3DFORMAT a_format) { return a_format == D3DFMT_D16 || a_format == D3DFMT_D24X8 || a_format == D3DFMT_D32; }

		void WantStencil(IDirect3D9* a_d3d, UINT a_adapter, D3DDEVTYPE a_type, D3DPRESENT_PARAMETERS* a_pp)
		{
			if (!a_pp || !a_pp->EnableAutoDepthStencil || !NoStencil(a_pp->AutoDepthStencilFormat)) {
				Log("dig: depth buffer asked for: %s, format %d", a_pp && a_pp->EnableAutoDepthStencil ? "auto" : "none/own", a_pp ? int(a_pp->AutoDepthStencilFormat) : -1);
				return;
			}
			// (Windowed, the back buffer's format may be left "unknown": the desktop's then.)
			D3DDISPLAYMODE mode{};
			D3DFORMAT      display = a_pp->BackBufferFormat;
			if ((a_pp->Windowed || display == D3DFMT_UNKNOWN) && a_d3d && SUCCEEDED(a_d3d->GetAdapterDisplayMode(a_adapter, &mode))) {
				display = mode.Format;
			}
			const D3DFORMAT back = a_pp->BackBufferFormat == D3DFMT_UNKNOWN ? display : a_pp->BackBufferFormat;
			const bool      ok = !a_d3d ||
			                (SUCCEEDED(a_d3d->CheckDeviceFormat(a_adapter, a_type, display, D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_SURFACE, D3DFMT_D24S8)) &&
								SUCCEEDED(a_d3d->CheckDepthStencilMatch(a_adapter, a_type, display, back, D3DFMT_D24S8)));
			Log("dig: depth buffer %d asked for (back buffer %d, display %d): %s", int(a_pp->AutoDepthStencilFormat), int(a_pp->BackBufferFormat), int(display),
				ok ? "D24S8 instead" : "D24S8 not supported");
			if (ok) {
				a_pp->AutoDepthStencilFormat = D3DFMT_D24S8;
			}
		}

		HRESULT __stdcall Reset(IDirect3DDevice9* a_device, D3DPRESENT_PARAMETERS* a_pp)
		{
			if (eraseState) {
				eraseState->Release();
				eraseState = nullptr;
			}
			IDirect3D9* d3d = nullptr;
			D3DDEVICE_CREATION_PARAMETERS params{};
			a_device->GetDirect3D(&d3d);
			a_device->GetCreationParameters(&params);
			WantStencil(d3d, params.AdapterOrdinal, params.DeviceType, a_pp);
			if (d3d) {
				d3d->Release();
			}
			const HRESULT result = resetHook.stdcall<HRESULT>(a_device, a_pp);
			if (FAILED(result)) {
				Log("dig: Direct3D reset FAILED (0x%08X)", static_cast<unsigned>(result));
			}
			return result;
		}

		// RenderWare's own depth buffers (its cameras' z rasters), the same way.
		HRESULT __stdcall CreateDepthStencilSurface(IDirect3DDevice9* a_device, UINT a_width, UINT a_height, D3DFORMAT a_format, D3DMULTISAMPLE_TYPE a_samples,
			DWORD a_quality, BOOL a_discard, IDirect3DSurface9** a_out, HANDLE* a_shared)
		{
			if (NoStencil(a_format)) {
				const HRESULT result =
					depthHook.stdcall<HRESULT>(a_device, a_width, a_height, D3DFMT_D24S8, a_samples, a_quality, a_discard, a_out, a_shared);
				if (SUCCEEDED(result)) {
					static bool logged = false;
					if (!std::exchange(logged, true)) {
						Log("dig: depth buffer %ux%u made D24S8 instead of %d", a_width, a_height, int(a_format));
					}
					return result;
				}
			}
			return depthHook.stdcall<HRESULT>(a_device, a_width, a_height, a_format, a_samples, a_quality, a_discard, a_out, a_shared);
		}

		HRESULT __stdcall CreateDevice(IDirect3D9* a_d3d, UINT a_adapter, D3DDEVTYPE a_type, HWND a_window, DWORD a_flags, D3DPRESENT_PARAMETERS* a_pp,
			IDirect3DDevice9** a_out)
		{
			WantStencil(a_d3d, a_adapter, a_type, a_pp);
			const HRESULT result = createDeviceHook.stdcall<HRESULT>(a_d3d, a_adapter, a_type, a_window, a_flags, a_pp, a_out);
			if (SUCCEEDED(result) && a_out && *a_out && !resetHook) {
				void** vtable = *reinterpret_cast<void***>(*a_out);
				resetHook = safetyhook::create_inline(vtable[16], reinterpret_cast<void*>(&Reset));  // IDirect3DDevice9::Reset
				depthHook = safetyhook::create_inline(vtable[29], reinterpret_cast<void*>(&CreateDepthStencilSurface));
			}
			Log("dig: Direct3D device %s, depth buffer %d", SUCCEEDED(result) ? "created" : "FAILED", a_pp ? int(a_pp->AutoDepthStencilFormat) : -1);
			return result;
		}

		IDirect3D9* __stdcall Create(UINT a_version)
		{
			IDirect3D9* d3d = createHook.stdcall<IDirect3D9*>(a_version);
			if (d3d && !createDeviceHook) {
				void** vtable = *reinterpret_cast<void***>(d3d);
				createDeviceHook = safetyhook::create_inline(vtable[16], reinterpret_cast<void*>(&CreateDevice));  // IDirect3D9::CreateDevice
			}
			return d3d;
		}
	}

	void InstallDepthStencil()
	{
		HMODULE d3d9 = ::LoadLibraryA("d3d9.dll");
		auto*   create = d3d9 ? reinterpret_cast<void*>(::GetProcAddress(d3d9, "Direct3DCreate9")) : nullptr;
		if (create) {
			createHook = safetyhook::create_inline(create, reinterpret_cast<void*>(&Create));
		}
		Log("dig: Direct3D hook %s", createHook ? "ok" : "FAILED");
	}

	void SetFadingPass(bool a_on)
	{
		fadingPass = a_on;
	}

	void InstallMeshes()
	{
		enabled = IniInt("Dig", "bCutMeshes", 1) != 0;
		renderHook = safetyhook::create_inline(reinterpret_cast<void*>(0x534310), reinterpret_cast<void*>(&Render));
		Log("dig: render hook %s (cutting %s)", renderHook ? "ok" : "FAILED", enabled ? "on" : "off");
		visibilityHook = safetyhook::create_inline(reinterpret_cast<void*>(0x554230), reinterpret_cast<void*>(&SetupEntityVisibility));
		Log("dig: visibility hook %s", visibilityHook ? "ok" : "FAILED");
		occlusionHook = safetyhook::create_inline(reinterpret_cast<void*>(0x7201C0), reinterpret_cast<void*>(&ProcessOccluders));
		Log("dig: occlusion hook %s", occlusionHook ? "ok" : "FAILED");
	}

	void UpdateMeshes(const Vec3& a_player, bool a_active)
	{
		++frame;
		if (!a_active) {
			touches.clear();
			boxes.clear();
			boxesGeneration = ~0ull;
			return;
		}
		// The dug blocks near the player, merged into boxes, when the digging changes or they walk on.
		const double dx = a_player.x - boxesCentre.x, dy = a_player.y - boxesCentre.y, dz = a_player.z - boxesCentre.z;
		if (Any() && (boxesGeneration != Generation() || boxesGround != GroundGeneration() || dx * dx + dy * dy + dz * dz > 24.0 * 24.0)) {
			boxesGeneration = Generation();
			boxesGround = GroundGeneration();
			boxesCentre = a_player;
			const float lo[3] = { float(a_player.x) - kEraseRange, float(a_player.y) - kEraseRange, float(a_player.z) - kEraseRange };
			const float hi[3] = { float(a_player.x) + kEraseRange, float(a_player.y) + kEraseRange, float(a_player.z) + kEraseRange };
			std::vector<Clip::Cube> cubes;
			Collect(lo, hi, cubes);
			// Only where GTA had ground: dug air (an explosion's, next to a wall) keeps GTA's walls.
			std::erase_if(cubes, [](const Clip::Cube& c) { return !HadGround(c[0], c[1], c[2]); });
			boxes = Clip::Merge(cubes, kReachUp);
			++stats.boxesRebuilt;
		} else if (!Any()) {
			boxes.clear();
		}
		static DWORD lastStats = ::GetTickCount();
		if (::GetTickCount() - lastStats > 5000) {
			lastStats = ::GetTickCount();
			if (Any()) {
				Log("dig stats 5s: %u frames drawn, %u with holes cut, touched max %u, over 512: %u, fading %u, boxes %u (rebuilt %u)", stats.frames,
					stats.erased, stats.maxTouched, stats.overflow, stats.skippedFade, unsigned(boxes.size()), stats.boxesRebuilt);
			}
			stats = {};
			// The dug blocks near the player: is there a Minecraft block under each (a floor), or air?
			if (Any()) {
				const float lo[3] = { float(a_player.x) - 6.0f, float(a_player.y) - 6.0f, float(a_player.z) - 6.0f };
				const float hi[3] = { float(a_player.x) + 6.0f, float(a_player.y) + 6.0f, float(a_player.z) + 6.0f };
				std::vector<Clip::Cube> nearby;
				Collect(lo, hi, nearby);
				unsigned withBlock = 0, open = 0;
				std::string sample;
				for (const auto& c : nearby) {
					if (SolidAt(c[0], c[1], c[2])) {
						++withBlock;  // revealed: a Minecraft block stands in it
						continue;
					}
					if (IsDug(c[0], c[1] - 1, c[2]) || SolidAt(c[0], c[1] - 1, c[2])) {
						continue;  // open, over more hole or over a block: fine
					}
					++open;  // open with nothing under it in Minecraft: a hole into the void
					if (sample.size() < 160) {
						char cell[40];
						std::snprintf(cell, sizeof(cell), " (%d %d %d)", c[0], c[1], c[2]);
						sample += cell;
					}
				}
				Log("dig holes near: %u dug, %u with a Minecraft block in them, %u open over nothing%s; solid sections known: %u", unsigned(nearby.size()), withBlock,
					open, sample.c_str(), SolidSections());
			}
			// The vehicles near the player, for chasing cars that stop moving in holes.
			if (Any()) {
				if (auto* pool = CPools::ms_pVehiclePool) {
					for (int i = 0; i < pool->m_nSize; ++i) {
						CVehicle* v = pool->GetAt(i);
						if (!v) {
							continue;
						}
						const CVector& p = v->GetPosition();
						const double   dx = p.x - a_player.x, dy = -p.y - a_player.z, dz = p.z - a_player.y;
						if (dx * dx + dy * dy + dz * dz > 20.0 * 20.0) {
							continue;
						}
						const CVector& s = v->m_vecMoveSpeed;
						Log("dig vehicle model %d at (%.1f %.1f %.1f): status %d, static %d, waiting %d, safe %d, collidable %d, dontSpeed %d, solid %d, speed %.3f",
							v->m_nModelIndex, p.x, p.z, -p.y, int(v->m_nStatus), int(v->bIsStatic), int(v->bIsStaticWaitingForCollision), int(v->bIsInSafePosition),
							int(v->bCollidable), int(v->bDontApplySpeed), int(v->bOnSolidSurface), std::sqrt(s.x * s.x + s.y * s.y + s.z * s.z));
					}
				}
			}
		}
		// GTA's traffic cruises "on rails" (no physics: at its path's height) until something hits it;
		// near a hole it drives on physics, so it falls in.
		if (frame % 15 == 0 && !boxes.empty()) {
			if (auto* pool = CPools::ms_pVehiclePool) {
				for (int i = 0; i < pool->m_nSize; ++i) {
					CVehicle* vehicle = pool->GetAt(i);
					if (!vehicle || vehicle->m_nStatus != STATUS_SIMPLE) {
						continue;
					}
					const CVector& p = vehicle->GetPosition();
					const float    mc[3] = { p.x, p.z, -p.y };
					for (const auto& b : boxes) {
						if (mc[0] + kRailsReach > b.lo[0] && mc[0] - kRailsReach < b.hi[0] && mc[1] + kRailsReach > b.lo[1] && mc[1] - kRailsReach < b.hi[1] &&
							mc[2] + kRailsReach > b.lo[2] && mc[2] - kRailsReach < b.hi[2]) {
							CCarCtrl::SwitchVehicleToRealPhysics(vehicle);
							break;
						}
					}
				}
			}
		}
		// Entities not drawn for a while (streamed out; their pointer may be reused).
		if (frame % 120 == 0) {
			std::erase_if(touches, [](const auto& a_kv) { return frame - a_kv.second.usedFrame > 120; });
		}
	}
}
