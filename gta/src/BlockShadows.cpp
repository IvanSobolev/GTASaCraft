// Minecraft's blocks throw shadows on GTA's world (SkyCraft's WorldRender.cpp).
#include "BlockShadows.h"

#include "Dig.h"

#include "plugin.h"
#include "CCamera.h"
#include "CShadows.h"
#include "CTimeCycle.h"

namespace gtacraft::BlockShadows
{
	namespace
	{
		// GTA projects at most 48 shadows a frame for everything (peds, cars, poles): ours take a share.
		constexpr std::size_t kMaxBoxes = 8;
		constexpr float       kRange = 40.0f;       // metres from the camera
		constexpr float       kContactGrow = 0.35f;  // the contact shadow reaches this far past the foot
		constexpr float       kMaxStretch = 6.0f;    // a low sun's shadow stops this far out

		std::vector<Dig::BlockBox> boxes;
		std::uint64_t              seenGeneration = 0;
		bool                       enabled = true;
		bool                       enabledRead = false;

		void Store(const CVector& a_centre, float a_halfX, float a_halfY, short a_intensity, float a_reachDown)
		{
			if (a_intensity <= 0 || a_halfX <= 0.0f || a_halfY <= 0.0f) {
				return;
			}
			CVector at = a_centre;
			CShadows::StoreShadowToBeRendered(SHADOW_DEFAULT, gpShadowCarTex, &at, 0.0f, a_halfY, a_halfX, 0.0f, a_intensity, 0, 0, 0, a_reachDown, false, 1.0f, nullptr,
				true);
		}
	}

	void Update(bool a_active)
	{
		if (!enabledRead) {
			enabledRead = true;
			enabled = IniInt("Render", "bBlockShadows", 1) != 0;
		}
		if (!a_active || !enabled) {
			return;
		}
		if (const auto generation = Dig::BlockBodiesGeneration(); generation != seenGeneration) {
			seenGeneration = generation;
			Dig::CollectBlockBoxes(boxes);
		}
		if (boxes.empty()) {
			return;
		}
		const CVector cam = TheCamera.GetPosition();
		auto          dist2 = [&](const Dig::BlockBox& a_b) {
			const float dx = (a_b.lo[0] + a_b.hi[0]) * 0.5f - cam.x, dy = (a_b.lo[1] + a_b.hi[1]) * 0.5f - cam.y;
			return dx * dx + dy * dy;
		};
		static std::vector<const Dig::BlockBox*> nearest;
		nearest.clear();
		for (const auto& b : boxes) {
			if (dist2(b) <= kRange * kRange) {
				nearest.push_back(&b);
			}
		}
		const std::size_t keep = std::min(nearest.size(), kMaxBoxes);
		std::partial_sort(nearest.begin(), nearest.begin() + keep, nearest.end(), [&](const auto* a, const auto* b) { return dist2(*a) < dist2(*b); });

		// The sun: GTA's direction to it, and how dark its shadows are now (0 at night, indoors).
		const RwV3d sun = CTimeCycle::m_vecDirnLightToSun;
		const short sunShadow = static_cast<short>(std::clamp(int(CTimeCycle::m_CurrentColours.m_nShadowStrength) * 3 / 4, 0, 255));
		const short contact = static_cast<short>(std::clamp(40 + int(CTimeCycle::m_CurrentColours.m_nShadowStrength) / 4, 0, 255));
		for (std::size_t i = 0; i < keep; ++i) {
			const auto&   b = *nearest[i];
			const float   halfX = (b.hi[0] - b.lo[0]) * 0.5f, halfY = (b.hi[1] - b.lo[1]) * 0.5f, height = b.hi[2] - b.lo[2];
			const CVector foot((b.lo[0] + b.hi[0]) * 0.5f, (b.lo[1] + b.hi[1]) * 0.5f, b.lo[2] + 0.2f);
			// Contact: right around the foot, onto whatever's within a block under it.
			Store(foot, halfX + kContactGrow, halfY + kContactGrow, contact, 1.2f);
			// The sun's: the footprint stretched away from the sun by the box's height.
			if (sun.z > 0.05f && sunShadow > 0) {
				float dx = -sun.x / sun.z * height, dy = -sun.y / sun.z * height;
				const float len = std::sqrt(dx * dx + dy * dy);
				if (len > kMaxStretch) {
					dx *= kMaxStretch / len, dy *= kMaxStretch / len;
				}
				const CVector centre(foot.x + dx * 0.5f, foot.y + dy * 0.5f, b.hi[2]);
				Store(centre, halfX + std::fabs(dx) * 0.5f, halfY + std::fabs(dy) * 0.5f, sunShadow, height + 4.0f);
			}
		}
	}
}
