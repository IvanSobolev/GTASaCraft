#include "Render.h"

#include "Arrows.h"
#include "BlockLights.h"
#include "Dig.h"
#include "Link.h"
#include "SkyRoof.h"
#include "Steve.h"

#include <d3d9.h>

#include "plugin.h"
#include "CCamera.h"
#include "CPlayerPed.h"
#include "CPointLights.h"
#include "game_sa/common.h"

namespace gtacraft::Render
{
	namespace
	{
		IDirect3DDevice9* Device()
		{
			return static_cast<IDirect3DDevice9*>(RwD3D9GetCurrentD3DDevice());
		}

		template <class T>
		void SafeRelease(T*& a_ptr)
		{
			if (a_ptr) {
				a_ptr->Release();
				a_ptr = nullptr;
			}
		}

		// Minecraft's RGBA8 (R in the low byte) -> Direct3D's A8R8G8B8 (B in the low byte).
		inline std::uint32_t RgbaToArgb(std::uint32_t p)
		{
			return (p & 0xFF00FF00u) | ((p & 0xFFu) << 16) | ((p >> 16) & 0xFFu);
		}

		// Everything we touch is put back exactly: RenderWare caches device state and would
		// otherwise draw GTA with ours.
		IDirect3DStateBlock9* savedState = nullptr;
		// GtaCraft.ini [Render] bGtaLightsOnBlocks.
		bool GtaLightsOnBlocks()
		{
			static const bool on = IniInt("Render", "bGtaLightsOnBlocks", 1) != 0;
			return on;
		}

		bool BeginState(IDirect3DDevice9* a_device)
		{
			if (!savedState && FAILED(a_device->CreateStateBlock(D3DSBT_ALL, &savedState))) {
				return false;
			}
			savedState->Capture();
			return true;
		}

		void EndState()
		{
			if (savedState) {
				savedState->Apply();
			}
		}

		// ---- overlay --------------------------------------------------------------------------

		IDirect3DTexture9* overlayTex = nullptr;
		UINT               overlayW = 0, overlayH = 0;
		bool               overlayFlipY = true;
		bool               haveOverlay = false;

		void UploadOverlay(IDirect3DDevice9* a_device)
		{
			auto& link = Link::Get();
			if (!link.AcquireOverlayFrame()) {
				return;
			}
			const auto* hdr = link.FrontHeader();
			if (hdr->width == 0 || hdr->height == 0 || hdr->width > proto::kMaxOverlayW || hdr->height > proto::kMaxOverlayH) {
				return;
			}
			if (!overlayTex || overlayW != hdr->width || overlayH != hdr->height) {
				SafeRelease(overlayTex);
				if (FAILED(a_device->CreateTexture(hdr->width, hdr->height, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &overlayTex, nullptr))) {
					Log("overlay: %ux%u texture creation failed", hdr->width, hdr->height);
					return;
				}
				overlayW = hdr->width;
				overlayH = hdr->height;
				Log("overlay texture %ux%u", overlayW, overlayH);
			}
			D3DLOCKED_RECT locked{};
			if (FAILED(overlayTex->LockRect(0, &locked, nullptr, 0))) {
				return;
			}
			const auto* src = reinterpret_cast<const std::uint32_t*>(link.FrontPixels());
			for (UINT y = 0; y < overlayH; ++y) {
				auto*       dst = reinterpret_cast<std::uint32_t*>(static_cast<std::uint8_t*>(locked.pBits) + std::size_t(y) * locked.Pitch);
				const auto* row = src + std::size_t(y) * overlayW;
				for (UINT x = 0; x < overlayW; ++x) {
					dst[x] = RgbaToArgb(row[x]);
				}
			}
			overlayTex->UnlockRect(0);
			overlayFlipY = (hdr->flags & 1) != 0;
			haveOverlay = true;
		}

		struct ScreenVertex
		{
			float x, y, z, rhw;
			float u, v;
		};
		struct ColorVertex
		{
			float     x, y, z, rhw;
			D3DCOLOR  color;
		};

		void DrawCursor(IDirect3DDevice9* a_device, float a_x, float a_y)
		{
			// Minecraft draws no cursor of its own into the overlay: a plain arrow, outlined.
			auto arrow = [&](float a_scale, D3DCOLOR a_color, float a_dx, float a_dy) {
				const float       h = 18.0f * a_scale;
				const ColorVertex v[3] = {
					{ a_x + a_dx, a_y + a_dy, 0.0f, 1.0f, a_color },
					{ a_x + a_dx + h * 0.6f, a_y + a_dy + h * 0.8f, 0.0f, 1.0f, a_color },
					{ a_x + a_dx, a_y + a_dy + h, 0.0f, 1.0f, a_color },
				};
				a_device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, v, sizeof(ColorVertex));
			};
			a_device->SetTexture(0, nullptr);
			a_device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
			a_device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
			a_device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
			a_device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
			a_device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
			a_device->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
			arrow(1.15f, D3DCOLOR_ARGB(255, 0, 0, 0), -1.5f, -2.0f);
			arrow(1.0f, D3DCOLOR_ARGB(255, 255, 255, 255), 0.0f, 0.0f);
		}

		// ---- world ----------------------------------------------------------------------------

		struct BlockVertex
		{
			float    x, y, z;
			D3DCOLOR color;
			float    u, v;
		};
		constexpr DWORD kBlockFvf = D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1;
		// The blocks' own: with the face's normal and how much of GTA's lights reach it, for those
		// lights (DrawWorld).
		struct SectionVertex
		{
			float    x, y, z;
			float    nx, ny, nz;
			D3DCOLOR color;
			D3DCOLOR reach;  // grey: GTA's lights' share here (the lit diffuse material, D3DMCS_COLOR2)
			float    u, v;
		};
		constexpr DWORD kSectionFvf = D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1;

		// GTA's lights know nothing of Minecraft's blocks: a car's lights outside would shine through
		// a wall onto the faces inside. Minecraft's own sky light says which faces are out in the open
		// (or see it through a gap): those take GTA's lights in full, a closed room or a tunnel none.
		D3DCOLOR LightReach(const proto::RenVertex& a_v)
		{
			const float sky = float((a_v.light >> 8) & 0xFF) / 15.0f;
			const float k = std::clamp((sky - 0.1f) / 0.9f, 0.0f, 1.0f);
			const auto  g = static_cast<std::uint32_t>(std::lround(k * k * 255.0f));
			return D3DCOLOR_ARGB(255, g, g, g);
		}
		constexpr float kBlockDepthBias = 1.0e-6f;  // depth units
		constexpr float kBlockSlopeBias = 1.0f;

		struct Section
		{
			std::int32_t                   sx{ 0 }, sy{ 0 }, sz{ 0 };
			std::vector<proto::RenVertex>  verts;
			IDirect3DVertexBuffer9*        vb[2]{};     // 0: solid and cutout, 1: translucent
			UINT                           count[2]{};  // vertices
			bool                           dirty{ true };
			float                          bakedTint[3]{ -1.0f, -1.0f, -1.0f };
			float                          bakedAmbient{ -2.0f };  // State::mcAmbient it was lit with
		};

		// How brightly Minecraft light levels (0..1: block and sky light / 15) light a block. In GTA's
		// world: the brighter of its block light and its sky light in GTA's sky colour, never quite
		// black. Away from it: Minecraft's own curve for the dimension (LightTexture: a level's
		// brightness lifted by the dimension's ambient light, then its default gamma).
		float LightLevel(float a_block, float a_sky, float a_tint, float a_floor)
		{
			const float ambient = St().mcAmbient;
			if (ambient < 0.0f) {
				return std::max(a_floor, std::pow(std::clamp(std::max(a_block, a_sky * a_tint), 0.0f, 1.25f), 1.4f));
			}
			auto bright = [ambient](float a_level) {
				const float l = std::clamp(a_level, 0.0f, 1.0f);
				const float h = l / (4.0f - 3.0f * l);
				return h + ambient * (1.0f - h);
			};
			const float x = std::max(bright(a_block), bright(a_sky));
			const float lifted = 1.0f - std::pow(1.0f - x, 4.0f);
			return x + (lifted - x) * 0.5f;
		}

		std::unordered_map<std::uint64_t, Section> sections;
		std::unordered_map<std::uint32_t, IDirect3DTexture9*> entityTextures;  // RenTexture ids
		EntityMesh                                 avatar;  // the live third-person model
		EntityMesh                                 body;    // the standing snapshot, split into parts
		EntityMesh                                 scene;   // every other entity, block entity and particle
		double                                     sceneOrigin[3]{};  // MC block the scene's positions are relative to
		std::vector<float>                         sceneXyz;          // the scene's vertices in GTA's world
		std::vector<BlockVertex>                   entityVerts;
		std::vector<std::uint32_t>                 atlasPixels;  // A8R8G8B8
		UINT                                       atlasW = 0, atlasH = 0;
		IDirect3DTexture9*                         atlasTex = nullptr;
		bool                                       atlasDirtyAll = false;
		std::vector<RECT>                          atlasDirty;

		std::uint64_t SectionKey(std::int32_t a_x, std::int32_t a_y, std::int32_t a_z)
		{
			return (std::uint64_t(std::uint32_t(a_x) & 0x3FFFFF) << 42) | (std::uint64_t(std::uint32_t(a_y) & 0xFFFFF) << 22) | (std::uint32_t(a_z) & 0x3FFFFF);
		}

		void ReleaseSection(Section& a_section)
		{
			SafeRelease(a_section.vb[0]);
			SafeRelease(a_section.vb[1]);
			a_section.count[0] = a_section.count[1] = 0;
		}

		void OnMessage(std::uint32_t a_type, const std::uint8_t* a_data, std::uint32_t a_bytes)
		{
			switch (a_type) {
			case proto::kRenClearAll:
				for (auto& [key, s] : sections) {
					ReleaseSection(s);
				}
				sections.clear();
				scene.batches.clear();
				scene.verts.clear();
				Dig::Clear();
				BlockLights::Clear();
				SkyRoof::Clear();
				break;
			case proto::kRenLights:
				BlockLights::OnLights(a_data, a_bytes);
				break;
			case proto::kRenDug:
				Dig::OnDug(a_data, a_bytes);
				if (a_bytes >= sizeof(proto::RenDug)) {
					proto::RenDug hdr;
					std::memcpy(&hdr, a_data, sizeof(hdr));
					SkyRoof::Invalidate(hdr.sx, hdr.sz);  // GTA's ground over it may be gone
				}
				break;
			case proto::kRenSolids:
				Dig::OnSolids(a_data, a_bytes);
				break;
			case proto::kRenAtlas:
				{
					if (a_bytes < sizeof(proto::RenAtlas)) {
						break;
					}
					proto::RenAtlas hdr;
					std::memcpy(&hdr, a_data, sizeof(hdr));
					if (hdr.width == 0 || hdr.height == 0 || hdr.width > 16384 || hdr.height > 16384 ||
						a_bytes < sizeof(hdr) + std::size_t(hdr.width) * hdr.height * 4) {
						break;
					}
					atlasW = hdr.width;
					atlasH = hdr.height;
					atlasPixels.resize(std::size_t(atlasW) * atlasH);
					const auto* src = reinterpret_cast<const std::uint32_t*>(a_data + sizeof(hdr));
					for (std::size_t i = 0; i < atlasPixels.size(); ++i) {
						atlasPixels[i] = RgbaToArgb(src[i]);
					}
					atlasDirtyAll = true;
					atlasDirty.clear();
					Log("block atlas %ux%u", atlasW, atlasH);
					break;
				}
			case proto::kRenAtlasRegion:
				{
					if (a_bytes < sizeof(proto::RenAtlasRegion) || atlasPixels.empty()) {
						break;
					}
					proto::RenAtlasRegion r;
					std::memcpy(&r, a_data, sizeof(r));
					if (r.x + r.width > atlasW || r.y + r.height > atlasH || a_bytes < sizeof(r) + std::size_t(r.width) * r.height * 4) {
						break;
					}
					const auto* src = reinterpret_cast<const std::uint32_t*>(a_data + sizeof(r));
					for (std::uint32_t y = 0; y < r.height; ++y) {
						auto* dst = atlasPixels.data() + std::size_t(r.y + y) * atlasW + r.x;
						for (std::uint32_t x = 0; x < r.width; ++x) {
							dst[x] = RgbaToArgb(src[std::size_t(y) * r.width + x]);
						}
					}
					if (!atlasDirtyAll) {
						atlasDirty.push_back({ LONG(r.x), LONG(r.y), LONG(r.x + r.width), LONG(r.y + r.height) });
					}
					break;
				}
			case proto::kRenSection:
				{
					if (a_bytes < sizeof(proto::RenSection)) {
						break;
					}
					proto::RenSection hdr;
					std::memcpy(&hdr, a_data, sizeof(hdr));
					const auto key = SectionKey(hdr.sx, hdr.sy, hdr.sz);
					if (hdr.vertexCount == 0 || a_bytes < sizeof(hdr) + std::size_t(hdr.vertexCount) * sizeof(proto::RenVertex)) {
						Dig::OnSectionLight(hdr.sx, hdr.sy, hdr.sz, nullptr, 0);
						if (auto it = sections.find(key); it != sections.end()) {
							ReleaseSection(it->second);
							sections.erase(it);
						}
						break;
					}
					auto& s = sections[key];
					s.sx = hdr.sx, s.sy = hdr.sy, s.sz = hdr.sz;
					s.verts.resize(hdr.vertexCount);
					std::memcpy(s.verts.data(), a_data + sizeof(hdr), std::size_t(hdr.vertexCount) * sizeof(proto::RenVertex));
					s.dirty = true;
					Dig::OnSectionLight(hdr.sx, hdr.sy, hdr.sz, s.verts.data(), hdr.vertexCount);
					break;
				}
			case proto::kRenTexture:
				{
					if (a_bytes < sizeof(proto::RenTexture)) {
						break;
					}
					proto::RenTexture hdr;
					std::memcpy(&hdr, a_data, sizeof(hdr));
					if (hdr.width == 0 || hdr.height == 0 || hdr.width > 4096 || hdr.height > 4096 ||
						a_bytes < sizeof(hdr) + std::size_t(hdr.width) * hdr.height * 4) {
						break;
					}
					auto* device = Device();
					IDirect3DTexture9* tex = nullptr;
					if (!device || FAILED(device->CreateTexture(hdr.width, hdr.height, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr))) {
						Log("entity texture %u (%ux%u) creation failed", hdr.id, hdr.width, hdr.height);
						break;
					}
					D3DLOCKED_RECT locked{};
					if (SUCCEEDED(tex->LockRect(0, &locked, nullptr, 0))) {
						const auto* src = reinterpret_cast<const std::uint32_t*>(a_data + sizeof(hdr));
						for (UINT y = 0; y < hdr.height; ++y) {
							auto* dst = reinterpret_cast<std::uint32_t*>(static_cast<std::uint8_t*>(locked.pBits) + std::size_t(y) * locked.Pitch);
							for (UINT x = 0; x < hdr.width; ++x) {
								dst[x] = RgbaToArgb(src[std::size_t(y) * hdr.width + x]);
							}
						}
						tex->UnlockRect(0);
					}
					auto& slot = entityTextures[hdr.id];
					SafeRelease(slot);
					slot = tex;
					Log("entity texture %u (%ux%u)", hdr.id, hdr.width, hdr.height);
					break;
				}
			case proto::kRenAvatar:
			case proto::kRenRagdoll:
				{
					if (a_bytes < sizeof(proto::RenAvatar)) {
						break;
					}
					proto::RenAvatar hdr;
					std::memcpy(&hdr, a_data, sizeof(hdr));
					const std::uint64_t need = sizeof(hdr) + std::uint64_t(hdr.batchCount) * sizeof(proto::RenBatch) + std::uint64_t(hdr.vertexCount) * sizeof(proto::RenVertex);
					if (a_bytes < need || (a_type == proto::kRenRagdoll && (hdr.batchCount == 0 || hdr.vertexCount == 0))) {
						break;  // a bad or empty body: keep the last one we had
					}
					EntityMesh& mesh = a_type == proto::kRenAvatar ? avatar : body;
					const auto* batches = reinterpret_cast<const proto::RenBatch*>(a_data + sizeof(hdr));
					const auto* verts = reinterpret_cast<const proto::RenVertex*>(batches + hdr.batchCount);
					mesh.batches.clear();
					for (std::uint32_t i = 0; i < hdr.batchCount; ++i) {
						if (std::uint64_t(batches[i].first) + batches[i].count <= hdr.vertexCount) {
							mesh.batches.push_back(batches[i]);
						}
					}
					mesh.verts.assign(verts, verts + hdr.vertexCount);
					static bool logged = false;
					if (a_type == proto::kRenRagdoll && !std::exchange(logged, true)) {
						Log("received the player's Minecraft body: %u triangles in %u part batches", hdr.vertexCount / 3, hdr.batchCount);
					}
					break;
				}
			case proto::kRenScene:
				{
					scene.batches.clear();
					scene.verts.clear();
					if (a_bytes < sizeof(proto::RenScene)) {
						break;
					}
					proto::RenScene hdr;
					std::memcpy(&hdr, a_data, sizeof(hdr));
					const std::uint64_t need = sizeof(hdr) + std::uint64_t(hdr.batchCount) * sizeof(proto::RenBatch) + std::uint64_t(hdr.vertexCount) * sizeof(proto::RenVertex);
					if (hdr.batchCount == 0 || a_bytes < need) {
						break;  // nothing near Minecraft's camera
					}
					sceneOrigin[0] = hdr.originX, sceneOrigin[1] = hdr.originY, sceneOrigin[2] = hdr.originZ;
					const auto* batches = reinterpret_cast<const proto::RenBatch*>(a_data + sizeof(hdr));
					const auto* verts = reinterpret_cast<const proto::RenVertex*>(batches + hdr.batchCount);
					for (std::uint32_t i = 0; i < hdr.batchCount; ++i) {
						if (std::uint64_t(batches[i].first) + batches[i].count <= hdr.vertexCount) {
							scene.batches.push_back(batches[i]);
						}
					}
					scene.verts.assign(verts, verts + hdr.vertexCount);
					break;
				}
			default:
				break;
			}
		}

		bool UploadAtlas(IDirect3DDevice9* a_device)
		{
			if (atlasPixels.empty()) {
				return false;
			}
			if (atlasDirtyAll) {
				SafeRelease(atlasTex);
				if (FAILED(a_device->CreateTexture(atlasW, atlasH, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &atlasTex, nullptr))) {
					Log("block atlas texture %ux%u creation failed", atlasW, atlasH);
					atlasPixels.clear();
					return false;
				}
				atlasDirty.assign(1, RECT{ 0, 0, LONG(atlasW), LONG(atlasH) });
				atlasDirtyAll = false;
			}
			for (const auto& r : atlasDirty) {
				D3DLOCKED_RECT locked{};
				if (FAILED(atlasTex->LockRect(0, &locked, &r, 0))) {
					continue;
				}
				for (LONG y = r.top; y < r.bottom; ++y) {
					std::memcpy(static_cast<std::uint8_t*>(locked.pBits) + std::size_t(y - r.top) * locked.Pitch, atlasPixels.data() + std::size_t(y) * atlasW + r.left,
						std::size_t(r.right - r.left) * 4);
				}
				atlasTex->UnlockRect(0);
			}
			atlasDirty.clear();
			return atlasTex != nullptr;
		}

		// Minecraft's light levels and fixed face shading, baked into the vertex colour; its sky light
		// in GTA's sky's colour (State::skyTint), its block light as it is.
		D3DCOLOR Bake(const proto::RenVertex& a_v, const float* a_tint)
		{
			static constexpr float kFaceShade[7] = { 1.0f, 0.5f, 1.0f, 0.8f, 0.8f, 0.6f, 0.6f };  // none, down, up, north, south, west, east
			const float block = float(a_v.light & 0xFF) / 15.0f;
			const float sky = float((a_v.light >> 8) & 0xFF) / 15.0f;
			const float shade = kFaceShade[std::min<std::uint32_t>((a_v.flags >> 4) & 7, 6)];
			auto channel = [&](int a_shift, float a_tint) {
				const float lit = LightLevel(block, sky, a_tint, 0.06f) * shade;
				return static_cast<std::uint32_t>(std::clamp(float((a_v.color >> a_shift) & 0xFF) * lit, 0.0f, 255.0f));
			};
			const std::uint32_t a = (a_v.color >> 24) & 0xFF;
			return D3DCOLOR_ARGB(a, channel(0, a_tint[0]), channel(8, a_tint[1]), channel(16, a_tint[2]));
		}

		void BuildSection(IDirect3DDevice9* a_device, Section& a_section, const float* a_tint)
		{
			ReleaseSection(a_section);
			// Face normals by vertex flags bits 4-6 (none, down, up, north, south, west, east), in GTA's axes.
			static constexpr float kNormals[7][3] = { { 0, 0, 1 }, { 0, 0, -1 }, { 0, 0, 1 }, { 0, 1, 0 }, { 0, -1, 0 }, { -1, 0, 0 }, { 1, 0, 0 } };
			std::vector<SectionVertex> out[2];
			// The same in Minecraft's axes: which cell a face looks out into (its light's).
			static constexpr int kOut[7][3] = { { 0, 0, 0 }, { 0, -1, 0 }, { 0, 1, 0 }, { 0, 0, -1 }, { 0, 0, 1 }, { -1, 0, 0 }, { 1, 0, 0 } };
			const float ox = float(a_section.sx) * 16.0f, oy = float(a_section.sy) * 16.0f, oz = float(a_section.sz) * 16.0f;
			// GTA's world roofing the blocks takes Minecraft's sky light away under it (SkyRoof).
			const bool                             roofed = SkyRoof::MayRoof(a_section.sx, a_section.sy, a_section.sz);
			std::unordered_map<std::uint64_t, int> caps;
			const std::size_t                      whole = a_section.verts.size() / 3 * 3;
			for (std::size_t t = 0; t < whole; t += 3) {
				const proto::RenVertex* tri = a_section.verts.data() + t;
				int                     cap = 15;
				if (roofed) {
					const int* o = kOut[std::min<std::uint32_t>((tri[0].flags >> 4) & 7, 6)];
					const int  cx = int(std::floor(ox + (tri[0].x + tri[1].x + tri[2].x) / 3.0f + float(o[0]) * 0.5f));
					const int  cy = int(std::floor(oy + (tri[0].y + tri[1].y + tri[2].y) / 3.0f + float(o[1]) * 0.5f));
					const int  cz = int(std::floor(oz + (tri[0].z + tri[1].z + tri[2].z) / 3.0f + float(o[2]) * 0.5f));
					const auto key = SectionKey(cx, cy, cz);
					auto       it = caps.find(key);
					if (it == caps.end()) {
						it = caps.emplace(key, SkyRoof::Cap(cx, cy, cz)).first;
					}
					cap = it->second;
				}
				for (int k = 0; k < 3; ++k) {
					proto::RenVertex v = tri[k];
					if (((v.light >> 8) & 0xFF) > std::uint32_t(cap)) {
						v.light = (v.light & ~0xFF00u) | (std::uint32_t(cap) << 8);
					}
					const int    pass = (v.flags & 2) ? 1 : 0;
					const float  mx = ox + v.x, my = oy + v.y, mz = oz + v.z;
					const float* n = kNormals[std::min<std::uint32_t>((v.flags >> 4) & 7, 6)];
					out[pass].push_back({ mx, -mz, my, n[0], n[1], n[2], Bake(v, a_tint), LightReach(v), v.u, v.v });  // MC -> GTA: (x, -z, y)
				}
			}
			for (int pass = 0; pass < 2; ++pass) {
				const UINT n = static_cast<UINT>(out[pass].size() / 3 * 3);
				if (n == 0) {
					continue;
				}
				IDirect3DVertexBuffer9* vb = nullptr;
				if (FAILED(a_device->CreateVertexBuffer(n * sizeof(SectionVertex), D3DUSAGE_WRITEONLY, kSectionFvf, D3DPOOL_MANAGED, &vb, nullptr))) {
					continue;
				}
				void* dst = nullptr;
				if (SUCCEEDED(vb->Lock(0, 0, &dst, 0))) {
					std::memcpy(dst, out[pass].data(), n * sizeof(SectionVertex));
					vb->Unlock();
					a_section.vb[pass] = vb;
					a_section.count[pass] = n;
				} else {
					vb->Release();
				}
			}
			a_section.dirty = false;
			std::copy(a_tint, a_tint + 3, a_section.bakedTint);
			a_section.bakedAmbient = St().mcAmbient;
		}

		// GTA's own lights of this frame (CPointLights: headlights, fires, explosions, muzzle flashes,
		// streetlamps' pools) on Minecraft's blocks, through Direct3D's fixed-function lighting: the
		// baked Minecraft light is the vertex colour's emissive part, GTA's lights come on top by each
		// face's normal (SkyCraft's WorldRender.cpp: Skyrim's lights on a Minecraft surface). Our own
		// lights for Minecraft's torches (BlockLights) are left out: the blocks have those baked in. How
		// much reaches each face is LightReach's (blocks don't stop GTA's lights).
		// Returns how many lights it switched on (none: lighting stays off).
		constexpr int kMaxBlockLights = 8;
		// RenderWare leaves its own lights in the device's slots (the sun and ambient lights it lit
		// the last ped or car with) and remembers them: switched on for our blocks they lit every
		// face at full strength whenever one of GTA's lights was near. All of them go off for the
		// blocks and are put back exactly afterwards.
		constexpr int kLightSlots = 16;
		struct SavedLight
		{
			bool      known;
			BOOL      enabled;
			D3DLIGHT9 light;
		};
		SavedLight savedLights[kLightSlots]{};

		int SetGtaLights(IDirect3DDevice9* a_device)
		{
			struct Pick
			{
				const CPointLight* light;
				float              score;
			};
			Pick          picks[kMaxBlockLights];
			int           count = 0;
			const CVector cam = TheCamera.GetPosition();
			for (unsigned i = 0; i < CPointLights::NumLights && i < 32; ++i) {
				const CPointLight& l = CPointLights::aLights[i];
				if (l.m_nType == PLTYPE_DARKLIGHT || l.m_fRange <= 0.1f || BlockLights::IsOurs(l.m_vecPosn) ||
					l.m_fColorRed + l.m_fColorGreen + l.m_fColorBlue < 0.02f) {
					continue;
				}
				const float score = (l.m_vecPosn - cam).Magnitude() - l.m_fRange;
				if (score > 80.0f) {
					continue;
				}
				int at = count < kMaxBlockLights ? count++ : kMaxBlockLights;
				if (at == kMaxBlockLights) {
					if (score >= picks[kMaxBlockLights - 1].score) {
						continue;
					}
					at = kMaxBlockLights - 1;
				}
				picks[at] = { &l, score };
				for (; at > 0 && picks[at].score < picks[at - 1].score; --at) {
					std::swap(picks[at], picks[at - 1]);
				}
			}
			if (count > 0) {
				for (int i = 0; i < kLightSlots; ++i) {
					auto& saved = savedLights[i];
					saved.known = SUCCEEDED(a_device->GetLight(i, &saved.light));
					saved.enabled = FALSE;
					if (saved.known && FAILED(a_device->GetLightEnable(i, &saved.enabled))) {
						saved.enabled = FALSE;
					}
					if (i >= count && saved.enabled) {
						a_device->LightEnable(i, FALSE);
					}
				}
			}
			for (int i = 0; i < count; ++i) {
				const CPointLight& l = *picks[i].light;
				D3DLIGHT9          d{};
				d.Type = l.m_nType == PLTYPE_SPOTLIGHT ? D3DLIGHT_SPOT : D3DLIGHT_POINT;
				d.Diffuse = { std::min(l.m_fColorRed, 1.0f), std::min(l.m_fColorGreen, 1.0f), std::min(l.m_fColorBlue, 1.0f), 1.0f };
				d.Position = { l.m_vecPosn.x, l.m_vecPosn.y, l.m_vecPosn.z };
				d.Range = l.m_fRange;
				// Bright up close, a fifth of it at its range (GTA fades its own the same way, linearly).
				d.Attenuation0 = 1.0f;
				d.Attenuation2 = 4.0f / (l.m_fRange * l.m_fRange);
				if (d.Type == D3DLIGHT_SPOT) {
					const float len = l.m_vecDirection.Magnitude();
					d.Direction = len > 1e-4f ? D3DVECTOR{ l.m_vecDirection.x / len, l.m_vecDirection.y / len, l.m_vecDirection.z / len } : D3DVECTOR{ 0.0f, 1.0f, 0.0f };
					d.Theta = 0.6f;
					d.Phi = 1.3f;
					d.Falloff = 1.0f;
				}
				a_device->SetLight(i, &d);
				a_device->LightEnable(i, TRUE);
			}
			if (count > 0) {
				D3DMATERIAL9 m{};
				m.Diffuse = { 1.0f, 1.0f, 1.0f, 1.0f };
				a_device->SetMaterial(&m);
				a_device->SetRenderState(D3DRS_LIGHTING, TRUE);
				a_device->SetRenderState(D3DRS_AMBIENT, 0);
				a_device->SetRenderState(D3DRS_COLORVERTEX, TRUE);
				a_device->SetRenderState(D3DRS_EMISSIVEMATERIALSOURCE, D3DMCS_COLOR1);
				a_device->SetRenderState(D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_COLOR2);  // LightReach
				a_device->SetRenderState(D3DRS_AMBIENTMATERIALSOURCE, D3DMCS_MATERIAL);
				a_device->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
				a_device->SetRenderState(D3DRS_NORMALIZENORMALS, TRUE);
				// The lit colour's alpha is the material's: the texture's alone decides what's cut out
				// and how see-through water and glass are.
				a_device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
				a_device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
			}
			static int logged = 0;
			if (count > 0 && logged < 5) {
				++logged;
				Log("GTA's lights on Minecraft's blocks: %d of %u", count, CPointLights::NumLights);
			}
			return count;
		}

		// RenderWare's lights back in their slots, as it left them (it skips setting what it thinks
		// is already there).
		void ClearGtaLights(IDirect3DDevice9* a_device, int a_count)
		{
			if (a_count <= 0) {
				return;
			}
			for (int i = 0; i < kLightSlots; ++i) {
				const auto& saved = savedLights[i];
				if (saved.known) {
					a_device->SetLight(i, &saved.light);
					a_device->LightEnable(i, saved.enabled);
				} else if (i < a_count) {
					a_device->LightEnable(i, FALSE);
				}
			}
		}

		// Textured, unlit, without fog, depth-tested: what everything of ours on a texture shares.
		void SetAtlasState(IDirect3DDevice9* a_device, IDirect3DTexture9* a_texture)
		{
			D3DMATRIX identity{};
			identity._11 = identity._22 = identity._33 = identity._44 = 1.0f;
			a_device->SetTransform(D3DTS_WORLD, &identity);
			a_device->SetVertexShader(nullptr);
			a_device->SetPixelShader(nullptr);
			a_device->SetTexture(0, a_texture);
			a_device->SetTexture(1, nullptr);
			a_device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
			a_device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
			a_device->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
			a_device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
			a_device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
			a_device->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
			a_device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
			a_device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
			a_device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
			a_device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
			a_device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
			a_device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
			a_device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
			a_device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
			a_device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
			a_device->SetRenderState(D3DRS_LIGHTING, FALSE);
			a_device->SetRenderState(D3DRS_FOGENABLE, FALSE);
			a_device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
			a_device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
			a_device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
			a_device->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
			a_device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
			a_device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
			a_device->SetFVF(kBlockFvf);
		}

		// Minecraft's block-breaking cracks (proto::kWeCrack): its destroy_stage textures (in the
		// bottom strip of the atlas) over every face of the box, blended the way Minecraft's
		// "crumbling" pass does (dst * src * 2: darker texels darken, mid-grey leaves it as it is).
		void DrawCracks(IDirect3DDevice9* a_device, const proto::WorldEntities& a_entities)
		{
			static std::vector<BlockVertex> verts;
			verts.clear();
			for (std::uint32_t i = 0; i < a_entities.count; ++i) {
				const auto& e = a_entities.entities[i];
				if (e.kind != proto::kWeCrack) {
					continue;
				}
				const float lo[3] = { e.x, e.y, e.z };
				const float hi[3] = { e.x + e.ext[0], e.y + e.ext[1], e.z + e.ext[2] };
				const float u0 = e.uv[0][0], v0 = e.uv[0][1], u1 = e.uv[0][2], v1 = e.uv[0][3];
				auto corner = [&](int a_c, float a_u, float a_v) {
					const float mx = (a_c & 1) ? hi[0] : lo[0], my = (a_c & 2) ? hi[1] : lo[1], mz = (a_c & 4) ? hi[2] : lo[2];
					return BlockVertex{ mx, -mz, my, D3DCOLOR_ARGB(255, 255, 255, 255), a_u, a_v };  // MC -> GTA: (x, -z, y)
				};
				// Corners: bit 0 = +x, bit 1 = +y, bit 2 = +z. Each face: top-left, top-right, bottom-right, bottom-left.
				static constexpr int kFaces[6][4] = {
					{ 2, 3, 1, 0 },  // north (-z)
					{ 7, 6, 4, 5 },  // south (+z)
					{ 6, 2, 0, 4 },  // west (-x)
					{ 3, 7, 5, 1 },  // east (+x)
					{ 6, 7, 3, 2 },  // up
					{ 0, 1, 5, 4 },  // down
				};
				for (const auto& f : kFaces) {
					const BlockVertex q[4] = { corner(f[0], u0, v0), corner(f[1], u1, v0), corner(f[2], u1, v1), corner(f[3], u0, v1) };
					verts.insert(verts.end(), { q[0], q[1], q[2], q[0], q[2], q[3] });
				}
			}
			if (verts.empty()) {
				return;
			}
			// Everything set here: there may have been no block sections drawn before.
			SetAtlasState(a_device, atlasTex);
			a_device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
			a_device->SetRenderState(D3DRS_ALPHATESTENABLE, TRUE);
			a_device->SetRenderState(D3DRS_ALPHAREF, 26);  // Minecraft discards below 0.1
			a_device->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATEREQUAL);
			a_device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
			a_device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_DESTCOLOR);
			a_device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_SRCCOLOR);
			// Pulled towards the camera, so the faces win over the block (or GTA ground) under them.
			const float bias = -2.0e-5f, slope = -1.0f;
			a_device->SetRenderState(D3DRS_DEPTHBIAS, *reinterpret_cast<const DWORD*>(&bias));
			a_device->SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS, *reinterpret_cast<const DWORD*>(&slope));
			a_device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, static_cast<UINT>(verts.size() / 3), verts.data(), sizeof(BlockVertex));
			const float zero = 0.0f;
			a_device->SetRenderState(D3DRS_DEPTHBIAS, *reinterpret_cast<const DWORD*>(&zero));
			a_device->SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS, *reinterpret_cast<const DWORD*>(&zero));
		}

		// ---- Minecraft's light things (proto::WorldEntities), built as SkyCraft's WorldRender.cpp's
		// BuildEntities does: arrows, tridents, dropped items and blocks, and shadows under mobs.

		constexpr float          kPi = 3.14159265f;
		std::vector<BlockVertex> thingVerts;

		// A quad in MC coords (TL, TR, BR, BL) with an atlas rect {u0, v0, u1, v1}.
		void ThingQuad(const float a_p[4][3], const float a_uv[4], D3DCOLOR a_color)
		{
			const float uv[4][2] = { { a_uv[0], a_uv[1] }, { a_uv[2], a_uv[1] }, { a_uv[2], a_uv[3] }, { a_uv[0], a_uv[3] } };
			for (int k : { 0, 1, 2, 0, 2, 3 }) {
				thingVerts.push_back({ a_p[k][0], -a_p[k][2], a_p[k][1], a_color, uv[k][0], uv[k][1] });  // MC -> GTA: (x, -z, y)
			}
		}

		// A brightness times a tint (RGBA8, 0 = none), as a vertex colour.
		D3DCOLOR Gray(float a_lit, std::uint32_t a_tint = 0)
		{
			float r = a_lit, g = a_lit, b = a_lit;
			if (a_tint) {
				r *= float(a_tint & 0xFF) / 255.0f;
				g *= float((a_tint >> 8) & 0xFF) / 255.0f;
				b *= float((a_tint >> 16) & 0xFF) / 255.0f;
			}
			auto c = [](float a_v) { return static_cast<std::uint32_t>(std::clamp(a_v * 255.0f, 0.0f, 255.0f)); };
			return D3DCOLOR_ARGB(255, c(r), c(g), c(b));
		}

		// A dropped block: a cube of side a_size centred at a_c (MC), turned a_yaw about the
		// vertical; a_uv: side, top and bottom rects.
		void ThingCube(const float a_c[3], float a_size, float a_yaw, const float a_uv[3][4], std::uint32_t a_topTint, float a_lit)
		{
			const float h = a_size * 0.5f, c = std::cos(a_yaw), s = std::sin(a_yaw);
			auto corner = [&](int a_i, float a_out[3]) {
				const float lx = (a_i & 1) ? h : -h, lz = (a_i & 4) ? h : -h;
				a_out[0] = a_c[0] + lx * c - lz * s;
				a_out[1] = a_c[1] + ((a_i & 2) ? h : -h);
				a_out[2] = a_c[2] + lx * s + lz * c;
			};
			// Corner bits: 1 = +x, 2 = +y, 4 = +z; each face TL, TR, BR, BL seen from outside:
			// south, north, east, west, top, bottom.
			static constexpr int   kFaces[6][4] = { { 6, 7, 5, 4 }, { 3, 2, 0, 1 }, { 7, 3, 1, 5 }, { 2, 6, 4, 0 }, { 2, 3, 7, 6 }, { 4, 5, 1, 0 } };
			static constexpr float kShade[6] = { 0.8f, 0.8f, 0.6f, 0.6f, 1.0f, 0.5f };  // Minecraft's face shading
			for (int f = 0; f < 6; ++f) {
				float p[4][3];
				for (int k = 0; k < 4; ++k) {
					corner(kFaces[f][k], p[k]);
				}
				ThingQuad(p, f == 4 ? a_uv[1] : f == 5 ? a_uv[2] : a_uv[0], Gray(a_lit * kShade[f], f == 4 ? a_topTint : 0));
			}
		}

		// Minecraft's arrow model (two crossed fins and a back plate, made smaller as in Skyrim) or
		// a trident's icon, at a_p flying along a_d (MC axes, unit length). Around that axis s is the
		// horizontal side and u the "up"; the fins sit at 45 degrees between them.
		void ThingArrow(const float a_p[3], const float a_d[3], const float a_uvSide[4], const float a_uvBack[4], bool a_trident, float a_lit)
		{
			float s[3] = { a_d[2], 0.0f, -a_d[0] };
			float sl = std::sqrt(s[0] * s[0] + s[2] * s[2]);
			if (sl < 1e-3f) {
				s[0] = 1.0f, s[2] = 0.0f, sl = 1.0f;
			}
			s[0] /= sl, s[2] /= sl;
			const float     u[3] = { s[1] * a_d[2] - s[2] * a_d[1], s[2] * a_d[0] - s[0] * a_d[2], s[0] * a_d[1] - s[1] * a_d[0] };
			constexpr float r = 0.70710678f;
			const float     fins[2][3] = { { (u[0] + s[0]) * r, (u[1] + s[1]) * r, (u[2] + s[2]) * r }, { (u[0] - s[0]) * r, (u[1] - s[1]) * r, (u[2] - s[2]) * r } };
			auto at = [&](float a_along, const float* a_q, float a_side, const float* a_q2, float a_side2, float a_out[3]) {
				for (int k = 0; k < 3; ++k) {
					a_out[k] = a_p[k] + a_d[k] * a_along + a_q[k] * a_side + (a_q2 ? a_q2[k] * a_side2 : 0.0f);
				}
			};
			const D3DCOLOR color = Gray(a_lit);
			if (!a_trident) {
				// Minecraft's ArrowModel (1/16 block units, scaled 0.9): fins 16 long and 4 wide from
				// x -12 (fletching) to +4 (head), and a 4x4 back plate at x -11.
				constexpr float k = 0.9f / 16.0f * 0.55f;
				for (const auto& q : fins) {
					float p[4][3];
					at(-12 * k, q, -2 * k, nullptr, 0, p[0]);
					at(4 * k, q, -2 * k, nullptr, 0, p[1]);
					at(4 * k, q, 2 * k, nullptr, 0, p[2]);
					at(-12 * k, q, 2 * k, nullptr, 0, p[3]);
					ThingQuad(p, a_uvSide, color);
				}
				float p[4][3];
				at(-11 * k, fins[0], -2 * k, fins[1], -2 * k, p[0]);
				at(-11 * k, fins[0], 2 * k, fins[1], -2 * k, p[1]);
				at(-11 * k, fins[0], 2 * k, fins[1], 2 * k, p[2]);
				at(-11 * k, fins[0], -2 * k, fins[1], 2 * k, p[3]);
				ThingQuad(p, a_uvBack, color);
			} else {
				// The icon's diagonal runs handle (bottom-left) to tip (top-right).
				constexpr float h = 0.9f;
				for (const auto& q : fins) {
					float p[4][3];
					at(0, q, h, nullptr, 0, p[0]);
					at(h, q, 0, nullptr, 0, p[1]);
					at(0, q, -h, nullptr, 0, p[2]);
					at(-h, q, 0, nullptr, 0, p[3]);
					ThingQuad(p, a_uvSide, color);
				}
			}
		}

		// The last flying arrow's atlas rects (side view, back plate), for the ones stuck in peds and
		// vehicles: the arrow was in the air just before.
		float                       arrowUv[2][4]{};
		bool                        haveArrowUv = false;
		std::vector<Arrows::Placed> stuckArrows;

		void DrawThings(IDirect3DDevice9* a_device, const proto::WorldEntities& a_entities)
		{
			thingVerts.clear();
			// Lit like a block under the open sky (away from GTA's world: in middling block light).
			const float lit = St().mcAmbient >= 0.0f ? LightLevel(0.6f, 0.0f, 1.0f, 0.2f) : std::max(0.2f, std::pow(std::clamp(St().dayLight, 0.0f, 1.0f), 1.4f));
			for (std::uint32_t i = 0; i < a_entities.count; ++i) {
				const auto& e = a_entities.entities[i];
				const float p[3] = { e.x, e.y, e.z };
				switch (e.kind) {
				case proto::kWeArrow:
				case proto::kWeTrident:
					{
						// Minecraft arrows face (sin yaw, sin pitch, cos yaw).
						const float yaw = e.yaw * kPi / 180.0f, pitch = e.pitch * kPi / 180.0f;
						const float d[3] = { std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch) };
						if (e.kind == proto::kWeArrow) {
							std::memcpy(arrowUv, e.uv, sizeof(arrowUv));
							haveArrowUv = true;
						}
						ThingArrow(p, d, e.uv[0], e.uv[1], e.kind == proto::kWeTrident, lit);
						break;
					}
				case proto::kWeItem:
					{
						// A flat sprite turning about the vertical.
						const float spin = e.yaw * kPi / 180.0f, half = e.scale * 0.5f;
						const float rx = std::cos(spin) * half, rz = std::sin(spin) * half;
						const float q[4][3] = {
							{ p[0] - rx, p[1] + half, p[2] - rz },
							{ p[0] + rx, p[1] + half, p[2] + rz },
							{ p[0] + rx, p[1] - half, p[2] + rz },
							{ p[0] - rx, p[1] - half, p[2] - rz },
						};
						ThingQuad(q, e.uv[0], Gray(lit));
						break;
					}
				case proto::kWeBlock:
					ThingCube(p, e.scale, e.yaw * kPi / 180.0f, e.uv, e.tint, lit);
					break;
				default:
					break;
				}
			}
			Arrows::Collect(stuckArrows);
			if (haveArrowUv) {
				for (const auto& a : stuckArrows) {
					ThingArrow(a.pos, a.dir, arrowUv[0], arrowUv[1], false, lit);
				}
			}
			if (thingVerts.empty()) {
				return;
			}
			SetAtlasState(a_device, atlasTex);
			a_device->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
			a_device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
			a_device->SetRenderState(D3DRS_ALPHATESTENABLE, TRUE);
			a_device->SetRenderState(D3DRS_ALPHAREF, 26);
			a_device->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATEREQUAL);
			a_device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, static_cast<UINT>(thingVerts.size() / 3), thingVerts.data(), sizeof(BlockVertex));
		}

		// Minecraft's soft round shadow under players and mobs (proto::kWeShadow): a dark disc lying
		// at their feet.
		IDirect3DTexture9* shadowTex = nullptr;

		void DrawShadows(IDirect3DDevice9* a_device, const proto::WorldEntities& a_entities)
		{
			// The Minecraft player's shadow belongs to CJ, and GTA draws his, unless Minecraft's model
			// stands in for him.
			CVector cj{};
			bool    skipCj = false;
			if (!Steve::ShowsAvatar()) {
				if (CPlayerPed* player = FindPlayerPed(-1)) {
					cj = player->GetPosition();
					skipCj = true;
				}
			}
			thingVerts.clear();
			for (std::uint32_t i = 0; i < a_entities.count; ++i) {
				const auto& e = a_entities.entities[i];
				if (e.kind != proto::kWeShadow) {
					continue;
				}
				const float gx = e.x, gy = -e.z, gz = e.y + 0.02f;  // GTA coords, a hair over the ground
				if (skipCj && std::fabs(gx - cj.x) < 0.5f && std::fabs(gy - cj.y) < 0.5f && std::fabs(gz - cj.z) < 2.5f) {
					continue;
				}
				const float       r = std::clamp(e.scale * 0.6f, 0.25f, 3.0f);
				const D3DCOLOR    c = D3DCOLOR_ARGB(255, 255, 255, 255);
				const BlockVertex q[4] = {
					{ gx - r, gy - r, gz, c, 0.0f, 0.0f },
					{ gx + r, gy - r, gz, c, 1.0f, 0.0f },
					{ gx + r, gy + r, gz, c, 1.0f, 1.0f },
					{ gx - r, gy + r, gz, c, 0.0f, 1.0f },
				};
				thingVerts.insert(thingVerts.end(), { q[0], q[1], q[2], q[0], q[2], q[3] });
			}
			if (thingVerts.empty()) {
				return;
			}
			if (!shadowTex) {
				constexpr UINT n = 32;
				if (FAILED(a_device->CreateTexture(n, n, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &shadowTex, nullptr))) {
					return;
				}
				D3DLOCKED_RECT locked{};
				if (SUCCEEDED(shadowTex->LockRect(0, &locked, nullptr, 0))) {
					for (UINT y = 0; y < n; ++y) {
						auto* row = reinterpret_cast<std::uint32_t*>(static_cast<std::uint8_t*>(locked.pBits) + std::size_t(y) * locked.Pitch);
						for (UINT x = 0; x < n; ++x) {
							const float dx = (float(x) + 0.5f) / n * 2.0f - 1.0f, dy = (float(y) + 0.5f) / n * 2.0f - 1.0f;
							const float a = std::clamp(1.0f - (dx * dx + dy * dy), 0.0f, 1.0f) * 0.5f;
							row[x] = D3DCOLOR_ARGB(static_cast<std::uint32_t>(a * 255.0f), 0, 0, 0);
						}
					}
					shadowTex->UnlockRect(0);
				}
			}
			SetAtlasState(a_device, shadowTex);
			a_device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
			a_device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
			a_device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
			a_device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
			a_device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
			a_device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
			a_device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
			// Pulled towards the camera, so the disc wins over the ground it lies on.
			const float bias = -2.0e-5f, slope = -1.0f, zero = 0.0f;
			a_device->SetRenderState(D3DRS_DEPTHBIAS, *reinterpret_cast<const DWORD*>(&bias));
			a_device->SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS, *reinterpret_cast<const DWORD*>(&slope));
			a_device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, static_cast<UINT>(thingVerts.size() / 3), thingVerts.data(), sizeof(BlockVertex));
			a_device->SetRenderState(D3DRS_DEPTHBIAS, *reinterpret_cast<const DWORD*>(&zero));
			a_device->SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS, *reinterpret_cast<const DWORD*>(&zero));
		}

		void DrawSelection(IDirect3DDevice9* a_device, const proto::WorldEntities& entities)
		{
			if (!entities.hasSelection) {
				return;
			}
			constexpr float e = 0.002f;
			const float     lo[3] = { entities.selMin[0] - e, entities.selMin[1] - e, entities.selMin[2] - e };
			const float     hi[3] = { entities.selMax[0] + e, entities.selMax[1] + e, entities.selMax[2] + e };
			struct LineVertex
			{
				float    x, y, z;
				D3DCOLOR color;
			};
			LineVertex v[24];
			int        n = 0;
			auto corner = [&](int i) {
				const float mx = (i & 1) ? hi[0] : lo[0], my = (i & 2) ? hi[1] : lo[1], mz = (i & 4) ? hi[2] : lo[2];
				return LineVertex{ mx, -mz, my, D3DCOLOR_ARGB(140, 0, 0, 0) };
			};
			static constexpr int kEdges[12][2] = { { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 }, { 0, 2 }, { 1, 3 }, { 4, 6 }, { 5, 7 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
			for (const auto& edge : kEdges) {
				v[n++] = corner(edge[0]);
				v[n++] = corner(edge[1]);
			}
			a_device->SetTexture(0, nullptr);
			a_device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
			a_device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
			a_device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
			a_device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
			a_device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
			a_device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
			a_device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
			a_device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
			a_device->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
			a_device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
			a_device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
			a_device->SetRenderState(D3DRS_LIGHTING, FALSE);
			a_device->SetVertexShader(nullptr);
			a_device->SetPixelShader(nullptr);
			a_device->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE);
			a_device->DrawPrimitiveUP(D3DPT_LINELIST, 12, v, sizeof(LineVertex));
		}
	}

	void Pump()
	{
		Link::Get().DrainRender(OnMessage, 48ull << 20);
	}

	void ClearWorld()
	{
		OnMessage(proto::kRenClearAll, nullptr, 0);
	}

	// Minecraft's mobs, other players, block entities (chests, signs, beds, ...) and particles
	// (proto::kRenScene), as Minecraft's own renderers draw them around its camera.
	static void DrawScene()
	{
		if (scene.batches.empty()) {
			return;
		}
		sceneXyz.resize(scene.verts.size() * 3);
		for (std::size_t i = 0; i < scene.verts.size(); ++i) {
			const auto& v = scene.verts[i];
			// MC -> GTA: (x, -z, y), in doubles until the sum.
			sceneXyz[i * 3 + 0] = float(sceneOrigin[0] + v.x);
			sceneXyz[i * 3 + 1] = float(-(sceneOrigin[2] + v.z));
			sceneXyz[i * 3 + 2] = float(sceneOrigin[1] + v.y);
		}
		DrawEntity(scene, sceneXyz.data(), -1.0f);
	}

	void DrawWorld(bool a_afterFading)
	{
		const auto& st = St();
		auto*       device = Device();
		if (!device || !st.enabled) {
			return;
		}
		const bool blocks = Link::Get().Valid() && st.mcInWorld;
		if (!blocks && !Steve::WantsDraw() && !Dig::Any()) {
			return;
		}
		// First what GTA drew inside dug blocks goes, and what's in the holes is drawn again (both
		// with the device as RenderWare left it).
		if (!a_afterFading) {
			if (Dig::EraseDug(device)) {
				Dig::RedrawInHoles();
			}
		} else {
			// GTA's pass over what fades in drew over the holes: they're cut again, and everything
			// of ours is drawn again over them.
			if (!Dig::EraseFaded(device)) {
				return;
			}
			Dig::RedrawInHoles();
		}
		if (!BeginState(device)) {
			return;
		}
		if (blocks && !sections.empty() && UploadAtlas(device)) {
			const float* tint = st.skyTint;
			int          built = 0;
			// GTA's roof over some columns changed (streamed in, dug out): their blocks lit again.
			static std::vector<std::pair<std::int32_t, std::int32_t>> roofChanged;
			SkyRoof::TakeChanged(roofChanged);
			if (!roofChanged.empty()) {
				for (auto& [key, s] : sections) {
					for (const auto& [sx, sz] : roofChanged) {
						if (s.sx == sx && s.sz == sz) {
							s.dirty = true;
							break;
						}
					}
				}
			}
			for (auto& [key, s] : sections) {
				const bool relight = std::fabs(s.bakedTint[0] - tint[0]) > 0.04f || std::fabs(s.bakedTint[1] - tint[1]) > 0.04f || std::fabs(s.bakedTint[2] - tint[2]) > 0.04f ||
				                     s.bakedAmbient != st.mcAmbient;
				if ((s.dirty || relight) && built < 96) {
					BuildSection(device, s, tint);
					++built;
				}
			}

			D3DMATRIX identity{};
			identity._11 = identity._22 = identity._33 = identity._44 = 1.0f;
			device->SetTransform(D3DTS_WORLD, &identity);
			device->SetVertexShader(nullptr);
			device->SetPixelShader(nullptr);
			device->SetFVF(kSectionFvf);
			device->SetTexture(0, atlasTex);
			device->SetTexture(1, nullptr);
			device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
			device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
			device->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
			device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
			device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
			device->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
			device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
			device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
			device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
			device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
			device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
			device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
			device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
			device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
			device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
			device->SetRenderState(D3DRS_LIGHTING, FALSE);
			device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
			device->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
			device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
			device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
			device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
			// The vertices' second colour is LightReach, never something to add on.
			device->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
			const int gtaLights = GtaLightsOnBlocks() ? SetGtaLights(device) : 0;

			// Blocks revealed under GTA's ground have their tops exactly at its height: pushed back a
			// hair, so GTA's surface wins there instead of the two flickering.
			const float bias = kBlockDepthBias, slope = kBlockSlopeBias;
			device->SetRenderState(D3DRS_DEPTHBIAS, *reinterpret_cast<const DWORD*>(&bias));
			device->SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS, *reinterpret_cast<const DWORD*>(&slope));

			// Solid and cutout blocks: depth-written, alpha-tested.
			device->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
			device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
			device->SetRenderState(D3DRS_ALPHATESTENABLE, TRUE);
			device->SetRenderState(D3DRS_ALPHAREF, 128);
			device->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATEREQUAL);
			for (auto& [key, s] : sections) {
				if (s.vb[0]) {
					device->SetStreamSource(0, s.vb[0], 0, sizeof(SectionVertex));
					device->DrawPrimitive(D3DPT_TRIANGLELIST, 0, s.count[0] / 3);
				}
			}
			// Translucent ones (water, glass, ice): blended over, depth-tested only.
			device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
			device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
			device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
			device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
			device->SetRenderState(D3DRS_ALPHAREF, 1);
			for (auto& [key, s] : sections) {
				if (s.vb[1]) {
					device->SetStreamSource(0, s.vb[1], 0, sizeof(SectionVertex));
					device->DrawPrimitive(D3DPT_TRIANGLELIST, 0, s.count[1] / 3);
				}
			}
			device->SetStreamSource(0, nullptr, 0, 0);
			ClearGtaLights(device, gtaLights);
			device->SetRenderState(D3DRS_LIGHTING, FALSE);
		}
		if (blocks) {
			DrawScene();
			static proto::WorldEntities entities;
			if (Link::Get().ReadWorldEntities(entities)) {
				DrawShadows(device, entities);
				if (UploadAtlas(device)) {
					DrawThings(device, entities);
					DrawCracks(device, entities);
				}
				DrawSelection(device, entities);
			}
		}
		Steve::Draw();
		EndState();
	}

	void DrawReflection()
	{
		auto* device = Device();
		if (!device || !St().enabled || !Steve::WantsReflection() || !BeginState(device)) {
			return;
		}
		Steve::DrawReflection();
		EndState();
	}

	const EntityMesh& Avatar()
	{
		return avatar;
	}

	const EntityMesh& Body()
	{
		return body;
	}

	void DrawEntity(const EntityMesh& a_mesh, const float* a_xyz, float a_brightness)
	{
		auto* device = Device();
		if (!device || a_mesh.verts.empty()) {
			return;
		}
		const bool   haveAtlas = UploadAtlas(device);
		const float* tint = St().skyTint;
		int          lastCell[3]{ INT_MIN, 0, 0 }, lastCap = 15;  // SkyRoof::Cap of the last triangle's cell
		D3DMATRIX   identity{};
		identity._11 = identity._22 = identity._33 = identity._44 = 1.0f;
		device->SetTransform(D3DTS_WORLD, &identity);
		device->SetVertexShader(nullptr);
		device->SetPixelShader(nullptr);
		device->SetFVF(kBlockFvf);
		device->SetTexture(1, nullptr);
		device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
		device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
		device->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
		device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
		device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
		device->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
		device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
		device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
		device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
		device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
		device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
		device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
		device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
		device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
		device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
		device->SetRenderState(D3DRS_LIGHTING, FALSE);
		device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
		device->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
		device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
		device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
		device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
		device->SetRenderState(D3DRS_ALPHATESTENABLE, TRUE);
		device->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATEREQUAL);
		device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
		device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
		// Opaque and cutout first (skin, armour), then the translucent layers over them.
		for (std::uint32_t pass = 0; pass < 2; ++pass) {
			device->SetRenderState(D3DRS_ZWRITEENABLE, pass == 0 ? TRUE : FALSE);
			device->SetRenderState(D3DRS_ALPHABLENDENABLE, pass == 0 ? FALSE : TRUE);
			device->SetRenderState(D3DRS_ALPHAREF, pass == 0 ? 26 : 1);
			for (const auto& b : a_mesh.batches) {
				if ((b.flags & 1) != pass || b.count < 3) {
					continue;
				}
				IDirect3DTexture9* tex = nullptr;
				if (b.texture == 0) {
					tex = haveAtlas ? atlasTex : nullptr;
				} else if (auto it = entityTextures.find(b.texture); it != entityTextures.end()) {
					tex = it->second;
				}
				if (!tex) {
					continue;
				}
				entityVerts.clear();
				for (std::uint32_t i = b.first; i + 3 <= b.first + b.count; i += 3) {
					const float* p[3] = { a_xyz + std::size_t(i) * 3, a_xyz + std::size_t(i + 1) * 3, a_xyz + std::size_t(i + 2) * 3 };
					// Minecraft's directional face shading from the posed triangle's normal (top 1.0,
					// sides 0.7, bottom 0.5). The posing is a proper rotation, so the winding holds.
					const float e1[3] = { p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2] };
					const float e2[3] = { p[2][0] - p[0][0], p[2][1] - p[0][1], p[2][2] - p[0][2] };
					const float n[3] = { e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0] };
					const float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
					const float nz = len > 1e-9f ? n[2] / len : 0.0f;
					const float faceShade = nz >= 0.0f ? 0.7f + 0.3f * nz : 0.7f + 0.2f * nz;
					// Under GTA's ground or roofs no sky light (SkyRoof), as for the blocks. GTA -> MC: (x, z, -y).
					int roofCap = 15;
					if (a_brightness < 0.0f) {
						const int cx = int(std::floor((p[0][0] + p[1][0] + p[2][0]) / 3.0f));
						const int cy = int(std::floor((p[0][2] + p[1][2] + p[2][2]) / 3.0f));
						const int cz = int(std::floor(-(p[0][1] + p[1][1] + p[2][1]) / 3.0f));
						if (cx != lastCell[0] || cy != lastCell[1] || cz != lastCell[2]) {
							lastCell[0] = cx, lastCell[1] = cy, lastCell[2] = cz;
							lastCap = SkyRoof::Cap(cx, cy, cz);
						}
						roofCap = lastCap;
					}
					for (int k = 0; k < 3; ++k) {
						const auto& v = a_mesh.verts[i + k];
						// Particles come without a normal (vertex flags bits 4-6 = 0): not shaded.
						const float shade = ((v.flags >> 4) & 7) == 7 ? faceShade : 1.0f;
						auto channel = [&](int a_shift, float a_tint) {
							float lit = a_brightness;
							if (lit < 0.0f) {
								lit = LightLevel(float(v.light & 0xFF) / 15.0f, float(std::min<int>((v.light >> 8) & 0xFF, roofCap)) / 15.0f, a_tint, 0.08f);
							}
							return static_cast<std::uint32_t>(std::clamp(float((v.color >> a_shift) & 0xFF) * lit * shade, 0.0f, 255.0f));
						};
						entityVerts.push_back({ p[k][0], p[k][1], p[k][2], D3DCOLOR_ARGB((v.color >> 24) & 0xFF, channel(0, tint[0]), channel(8, tint[1]), channel(16, tint[2])), v.u,
							v.v });
					}
				}
				if (entityVerts.empty()) {
					continue;
				}
				device->SetTexture(0, tex);
				device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, static_cast<UINT>(entityVerts.size() / 3), entityVerts.data(), sizeof(BlockVertex));
			}
		}
	}

	void DrawOverlay()
	{
		auto& st = St();
		auto* device = Device();
		if (!device) {
			return;
		}
		D3DVIEWPORT9 vp{};
		if (SUCCEEDED(device->GetViewport(&vp)) && vp.Width > 0 && vp.Height > 0) {
			st.viewportW = static_cast<int>(vp.Width);
			st.viewportH = static_cast<int>(vp.Height);
		}
		auto& link = Link::Get();
		if (!link.Valid() || !link.McAlive() || !st.mcInWorld || !st.enabled) {
			return;
		}
		UploadOverlay(device);
		// Minecraft's hand and HUD while it drives, its HUD alone while GTA drives a vehicle with CJ
		// (Minecraft leaves the hand out then); not over cutscenes or scripts.
		if (!haveOverlay || !overlayTex || st.gtaMenuOpen || !(st.puppeting || st.hudOnly)) {
			return;
		}
		if (!BeginState(device)) {
			return;
		}
		const float w = float(vp.Width), h = float(vp.Height);
		// The part of the screen [x0, x1) x [y0, y1) with the overlay's pixels there.
		auto drawRect = [&](float a_x0, float a_y0, float a_x1, float a_y1) {
			if (a_x1 <= a_x0 || a_y1 <= a_y0) {
				return;
			}
			auto v = [&](float a_y) { return overlayFlipY ? 1.0f - a_y / h : a_y / h; };
			const ScreenVertex quad[4] = {
				{ a_x0 - 0.5f, a_y0 - 0.5f, 0.0f, 1.0f, a_x0 / w, v(a_y0) },
				{ a_x1 - 0.5f, a_y0 - 0.5f, 0.0f, 1.0f, a_x1 / w, v(a_y0) },
				{ a_x0 - 0.5f, a_y1 - 0.5f, 0.0f, 1.0f, a_x0 / w, v(a_y1) },
				{ a_x1 - 0.5f, a_y1 - 0.5f, 0.0f, 1.0f, a_x1 / w, v(a_y1) },
			};
			device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(ScreenVertex));
		};
		// Minecraft's crosshair and attack indicator: drawn with Minecraft's invert blend (out = src *
		// (1 - dst) + dst * (1 - src)) against GTA's picture, in a pass of their own, and left out of
		// the main one (SkyCraft's Overlay.cpp). Around the screen centre, where Minecraft puts the
		// crosshair (15 GUI pixels) and the attack indicator under it (16 x 16 from 9 GUI pixels down).
		const bool  invert = st.mcCrosshair && st.mcGuiScale > 0 && overlayW > 0;
		const float g = invert ? float(st.mcGuiScale) * w / float(overlayW) : 0.0f;
		const float cx = std::floor(w * 0.5f), cy = std::floor(h * 0.5f);
		const float rx0 = cx - std::ceil(12.0f * g), ry0 = cy - std::ceil(12.0f * g), rx1 = cx + std::ceil(12.0f * g), ry1 = cy + std::ceil(28.0f * g);
		device->SetVertexShader(nullptr);
		device->SetPixelShader(nullptr);
		device->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
		device->SetTexture(0, overlayTex);
		device->SetTexture(1, nullptr);
		device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
		device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
		device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
		device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
		device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
		device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
		device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
		device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
		device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
		device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
		device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
		device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
		device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
		device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
		device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
		device->SetRenderState(D3DRS_LIGHTING, FALSE);
		device->SetRenderState(D3DRS_FOGENABLE, FALSE);
		device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
		device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
		device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
		device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
		device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
		device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
		device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);  // premultiplied alpha straight from Minecraft
		device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
		if (invert) {
			drawRect(0.0f, 0.0f, w, ry0);
			drawRect(0.0f, ry1, w, h);
			drawRect(0.0f, ry0, rx0, ry1);
			drawRect(rx1, ry0, w, ry1);
			// Minecraft's BlendFunction.INVERT; the back buffer's alpha is left alone.
			device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_INVDESTCOLOR);
			device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCCOLOR);
			device->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE);
			drawRect(rx0, ry0, rx1, ry1);
			device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
			device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
			device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
		} else {
			drawRect(0.0f, 0.0f, w, h);
		}
		if (st.mcScreenOpen && st.puppeting) {
			const float sx = overlayW ? w / float(overlayW) : 1.0f, sy = overlayH ? h / float(overlayH) : 1.0f;
			DrawCursor(device, float(st.cursorX) * sx, float(st.cursorY) * sy);
		}
		EndState();
	}

	void OnDeviceLost()
	{
		SafeRelease(savedState);
	}
}
