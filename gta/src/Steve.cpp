#include "Steve.h"

#include "Render.h"

#include "plugin.h"
#include "CCutsceneMgr.h"
#include "CPlayerPed.h"
#include "ePedBones.h"
#include "eModelID.h"
#include "game_sa/common.h"
#include "safetyhook.hpp"

namespace gtacraft::Steve
{
	namespace
	{
		struct V
		{
			float x{ 0 }, y{ 0 }, z{ 0 };
		};
		V operator+(V a, V b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
		V operator-(V a, V b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
		V operator*(V a, float s) { return { a.x * s, a.y * s, a.z * s }; }
		float Dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
		V Cross(V a, V b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
		V Unit(V a, V a_fallback)
		{
			const float l = std::sqrt(Dot(a, a));
			return l > 1e-5f ? a * (1.0f / l) : a_fallback;
		}

		// RenderWare's row-vector matrix: p' = x * r + y * u + z * a + p.
		struct M
		{
			V r{ 1, 0, 0 }, u{ 0, 1, 0 }, a{ 0, 0, 1 }, p;
		};
		M FromRw(const RwMatrix& m)
		{
			return { { m.right.x, m.right.y, m.right.z }, { m.up.x, m.up.y, m.up.z }, { m.at.x, m.at.y, m.at.z }, { m.pos.x, m.pos.y, m.pos.z } };
		}
		V Dir(const M& m, V v) { return m.r * v.x + m.u * v.y + m.a * v.z; }
		V Pt(const M& m, V v) { return Dir(m, v) + m.p; }
		// a_first, then a_second.
		M Then(const M& a_first, const M& a_second)
		{
			return { Dir(a_second, a_first.r), Dir(a_second, a_first.u), Dir(a_second, a_first.a), Pt(a_second, a_first.p) };
		}
		M Inverse(const M& m)
		{
			// Rows r, u, a; the inverse of the 3x3 is the adjugate's transpose over the determinant.
			const V     c0 = Cross(m.u, m.a), c1 = Cross(m.a, m.r), c2 = Cross(m.r, m.u);
			const float det = Dot(m.r, c0);
			const float k = std::fabs(det) > 1e-12f ? 1.0f / det : 0.0f;
			M           inv;
			inv.r = V{ c0.x, c1.x, c2.x } * k;
			inv.u = V{ c0.y, c1.y, c2.y } * k;
			inv.a = V{ c0.z, c1.z, c2.z } * k;
			inv.p = V{} - Dir(inv, m.p);
			return inv;
		}
		// The shortest rotation taking unit a_from to unit a_to, applied to a_v.
		V Swing(V a_v, V a_from, V a_to, V a_flipAxis)
		{
			const float c = Dot(a_from, a_to);
			if (c < -0.9999f) {
				// Opposite: half a turn about an axis across the limb.
				const V k = a_flipAxis;
				return k * (2.0f * Dot(k, a_v)) - a_v;
			}
			const V w = Cross(a_from, a_to);
			const V wv = Cross(w, a_v);
			return a_v + wv + Cross(w, wv) * (1.0f / (1.0f + c));
		}

		// ---- hiding CJ without stopping his animation -------------------------------------------
		// His atomics render nothing while the clump keeps animating (bones are still updated in
		// PreRender, so cutscenes and the anim system carry on exactly as without us).

		RpAtomic* RenderNothing(RpAtomic* a_atomic)
		{
			return a_atomic;
		}

		struct Hidden
		{
			RpClump*                                              clump;
			std::vector<std::pair<RpAtomic*, RpAtomicCallBackRender>> saved;
		};
		std::vector<Hidden> hidden;

		template <class F>
		void ForAtomics(RpClump* a_clump, F&& a_fn)
		{
			RpClumpForAllAtomics(
				a_clump, [](RpAtomic* a_atomic, void* a_data) -> RpAtomic* {
					(*static_cast<F*>(a_data))(a_atomic);
					return a_atomic;
				},
				&a_fn);
		}

		void Hide(RpClump* a_clump)
		{
			auto it = std::find_if(hidden.begin(), hidden.end(), [&](const Hidden& h) { return h.clump == a_clump; });
			if (it == hidden.end()) {
				hidden.push_back({ a_clump, {} });
				it = std::prev(hidden.end());
			}
			// Every frame: GTA adds atomics (clothes rebuilt) and may reset callbacks.
			ForAtomics(a_clump, [&](RpAtomic* a_atomic) {
				if (a_atomic->renderCallBack == RenderNothing) {
					return;
				}
				auto saved = std::find_if(it->saved.begin(), it->saved.end(), [&](const auto& s) { return s.first == a_atomic; });
				if (saved == it->saved.end()) {
					it->saved.emplace_back(a_atomic, a_atomic->renderCallBack);
				} else {
					saved->second = a_atomic->renderCallBack;
				}
				a_atomic->renderCallBack = RenderNothing;
			});
		}

		void Show(const Hidden& a_hidden)
		{
			// Only atomics the clump still has, so a freed one is never touched.
			ForAtomics(a_hidden.clump, [&](RpAtomic* a_atomic) {
				if (a_atomic->renderCallBack != RenderNothing) {
					return;
				}
				auto saved = std::find_if(a_hidden.saved.begin(), a_hidden.saved.end(), [&](const auto& s) { return s.first == a_atomic; });
				a_atomic->renderCallBack = saved != a_hidden.saved.end() && saved->second ? saved->second : AtomicDefaultRenderCallBack;
			});
		}

		// ---- CJ's skeleton -------------------------------------------------------------------

		enum Joint
		{
			kPelvis,
			kChest,
			kNeck,
			kHead,
			kRShoulder,
			kRWrist,
			kLShoulder,
			kLWrist,
			kRHip,
			kRAnkle,
			kLHip,
			kLAnkle,
			kRToe,
			kLToe,
			kJointCount
		};
		// The first of each that the skeleton has. Cutscene models number their head bones
		// differently (no 8), and some have no toes; the neck and spine stand in.
		constexpr int kBoneIds[kJointCount][4] = { { BONE_PELVIS, BONE_PELVIS1 }, { BONE_UPPERTORSO, BONE_SPINE1 }, { BONE_NECK, BONE_UPPERTORSO },
			{ BONE_HEAD, BONE_HEAD1, BONE_HEAD2, BONE_NECK }, { BONE_RIGHTSHOULDER }, { BONE_RIGHTWRIST, BONE_RIGHTELBOW }, { BONE_LEFTSHOULDER },
			{ BONE_LEFTWRIST, BONE_LEFTELBOW }, { BONE_RIGHTHIP }, { BONE_RIGHTANKLE, BONE_RIGHTKNEE }, { BONE_LEFTHIP }, { BONE_LEFTANKLE, BONE_LEFTKNEE },
			{ BONE_RIGHTFOOT }, { BONE_LEFTFOOT } };

		struct Skeleton
		{
			RpHAnimHierarchy* hier{ nullptr };
			const RwMatrix*   skinToBone{ nullptr };
			int               index[kJointCount]{};
		};

		// a_why: what's missing, when it fails (for the log).
		bool FindSkeleton(CEntity* a_entity, Skeleton& a_out, char* a_why = nullptr, std::size_t a_whyBytes = 0)
		{
			auto fail = [&](const char* a_fmt, int a_arg = 0) {
				if (a_why) {
					std::snprintf(a_why, a_whyBytes, a_fmt, a_arg);
				}
				return false;
			};
			RpClump* clump = a_entity ? a_entity->m_pRwClump : nullptr;
			if (!clump || a_entity->m_pRwObject->type != rpCLUMP) {
				return fail("not a clump");
			}
			RpHAnimHierarchy* hier = GetAnimHierarchyFromSkinClump(clump);
			if (!hier || !hier->pMatrixArray || hier->numNodes <= 0) {
				return fail("no bone hierarchy");
			}
			RpSkin* skin = nullptr;
			int     atomics = 0;
			ForAtomics(clump, [&](RpAtomic* a_atomic) {
				++atomics;
				if (!skin && a_atomic->geometry) {
					skin = RpSkinGeometryGetSkin(a_atomic->geometry);
				}
			});
			const RwMatrix* skinToBone = skin ? RpSkinGetSkinToBoneMatrices(skin) : nullptr;
			if (!skinToBone) {
				return fail("no skinned mesh (%d atomics)", atomics);
			}
			for (int j = 0; j < kJointCount; ++j) {
				RwInt32 i = -1;
				for (int id : kBoneIds[j]) {
					if (id != 0 && (i = RpHAnimIDGetIndex(hier, id)) >= 0 && i < hier->numNodes) {
						break;
					}
					i = -1;
				}
				if (i < 0) {
					if (j == kRToe || j == kLToe) {
						a_out.index[j] = -1;  // optional: forward then comes from the shoulders
						continue;
					}
					if (a_why && hier->pNodeInfo) {
						// Which bones it does have, to map them.
						int n = std::snprintf(a_why, a_whyBytes, "no bone %d; has", kBoneIds[j][0]);
						for (int k = 0; k < hier->numNodes && n > 0 && std::size_t(n) < a_whyBytes; ++k) {
							n += std::snprintf(a_why + n, a_whyBytes - n, " %d", hier->pNodeInfo[k].nodeID);
						}
						return false;
					}
					return fail("no bone %d", kBoneIds[j][0]);
				}
				a_out.index[j] = i;
			}
			a_out.hier = hier;
			a_out.skinToBone = skinToBone;
			return true;
		}

		// ---- state ---------------------------------------------------------------------------

		bool                 replaceCJ = true;
		bool                 avatarShown = false;
		safetyhook::InlineHook realTimeShadowHook;
		safetyhook::InlineHook blobShadowHook;

		// CJ's shadow (the real-time one, or the blob of low shadow settings) is drawn even while he
		// isn't: none while Game hides him (bDontRender: Minecraft drives).
		bool HiddenCJ(const CEntity* a_entity)
		{
			const CPlayerPed* player = FindPlayerPed(-1);
			return player && a_entity == player && player->bDontRender;
		}

		// CRealTimeShadowManager::DoShadowThisFrame
		void __fastcall RealTimeShadow(void* a_manager, void*, CPhysical* a_physical)
		{
			if (!HiddenCJ(a_physical)) {
				realTimeShadowHook.thiscall<void>(a_manager, a_physical);
			}
		}

		// CShadows::StoreShadowForPedObject
		void BlobShadow(CEntity* a_ped, float a_dx, float a_dy, float a_frontX, float a_frontY, float a_sideX, float a_sideY)
		{
			if (!HiddenCJ(a_ped)) {
				blobShadowHook.call<void>(a_ped, a_dx, a_dy, a_frontX, a_frontY, a_sideX, a_sideY);
			}
		}
		Vec3                 avatarFeet;
		bool                 gtaAnimates = false;
		bool                 havePlayer = false;
		Vec3                 playerFeet;
		float                playerYaw = 0.0f;
		std::vector<float>   posed;
		std::uint32_t        loggedTargets = ~0u;

		// Whatever plays CJ while GTA animates him.
		void Targets(std::vector<CEntity*>& a_out)
		{
			a_out.clear();
			if (!replaceCJ || !St().enabled || Render::Body().verts.empty()) {
				return;
			}
			if (CCutsceneMgr::ms_running) {
				const unsigned n = std::min<unsigned>(CCutsceneMgr::ms_numCutsceneObjs, 50u);
				for (unsigned i = 0; i < n; ++i) {
					CCutsceneObject* object = CCutsceneMgr::ms_pCutsceneObjects[i];
					if (object && object->m_nModelIndex == MODEL_CSPLAY && object->m_pRwObject && object->bIsVisible) {
						a_out.push_back(object);
					}
				}
				return;
			}
			if (gtaAnimates) {
				// Not while a script keeps him invisible.
				if (CPlayerPed* player = FindPlayerPed(-1); player && player->m_pRwObject && player->bIsVisible) {
					a_out.push_back(player);
				}
			}
		}

		bool ClumpAlive(RpClump* a_clump)
		{
			if (CPlayerPed* player = FindPlayerPed(-1); player && player->m_pRwClump == a_clump) {
				return true;
			}
			const unsigned n = std::min<unsigned>(CCutsceneMgr::ms_numCutsceneObjs, 50u);
			for (unsigned i = 0; i < n; ++i) {
				if (CCutsceneMgr::ms_pCutsceneObjects[i] && CCutsceneMgr::ms_pCutsceneObjects[i]->m_pRwClump == a_clump) {
					return true;
				}
			}
			return false;
		}

		// Minecraft's six parts on CJ's bones. Head and body ride their bones rigidly from where
		// they are in CJ's bind pose (which stands upright); arms and legs swing from
		// their shoulder or hip on the body to point where CJ's limb points, shoulder to wrist and
		// hip to ankle, since CJ's bind pose needn't have his arms hanging the way Steve's do.
		bool Pose(CEntity* a_entity, std::vector<float>& a_out)
		{
			Skeleton sk;
			if (!FindSkeleton(a_entity, sk)) {
				return false;
			}
			const auto& body = Render::Body();
			const CVector entityPos = a_entity->GetPosition();
			const V       origin{ entityPos.x, entityPos.y, entityPos.z };

			// The hierarchy's matrices are world space, or (rpHANIMHIERARCHYLOCALSPACEMATRICES)
			// relative to the frame above its root, the clump's. Not guessed from the entity's
			// position: a cutscene object stays at the cutscene's origin while its animation
			// carries the body metres away (and further at every cut).
			M          toWorld;
			const bool local = (sk.hier->flags & rpHANIMHIERARCHYLOCALSPACEMATRICES) != 0;
			if (local) {
				RwFrame* root = sk.hier->parentFrame ? RwFrameGetParent(sk.hier->parentFrame) : nullptr;
				if (!root) {
					root = RpClumpGetFrame(a_entity->m_pRwClump);
				}
				toWorld = FromRw(*RwFrameGetLTM(root));
			}
			static bool logged = false;
			if (!std::exchange(logged, true)) {
				const V pelvis = Pt(toWorld, FromRw(sk.hier->pMatrixArray[sk.index[kPelvis]]).p);
				Log("Steve: CJ's bone matrices are %s; pelvis %.2f m from the entity", local ? "clump-local" : "world space", std::sqrt(Dot(pelvis - origin, pelvis - origin)));
			}
			M world[kJointCount], delta[kJointCount], bind[kJointCount];
			for (int j = 0; j < kJointCount; ++j) {
				const int i = sk.index[j];
				if (i < 0) {
					continue;  // a toe this skeleton doesn't have
				}
				world[j] = Then(FromRw(sk.hier->pMatrixArray[i]), toWorld);
				const M toBone = FromRw(sk.skinToBone[i]);
				delta[j] = Then(toBone, world[j]);  // skin space at bind -> world now: CJ's own skinning
				bind[j] = Inverse(toBone);          // the bone in skin space at bind
			}

			// Which way CJ stands in his skin space is read off his bind pose, not assumed (it isn't
			// GTA's +Y-forward, Z-up): up from the pelvis to the neck, forward from his ankles to his
			// toes (no bone naming can get that backwards). "Body space" is that frame at the
			// pelvis: X right, Y forward, Z up.
			const V up = Unit(bind[kNeck].p - bind[kPelvis].p, { 0, 0, 1 });
			V forward;
			if (sk.index[kRToe] >= 0 && sk.index[kLToe] >= 0) {
				forward = (bind[kRToe].p - bind[kRAnkle].p) + (bind[kLToe].p - bind[kLAnkle].p);
			} else {
				// No toes (cutscene CJ): from the shoulders, GTA's "R" ones being on his right.
				forward = Cross(up, bind[kRShoulder].p - bind[kLShoulder].p);
			}
			forward = Unit(forward - up * Dot(forward, up), { 0, 1, 0 });
			const V right = Cross(forward, up);
			const M bodyToSkin{ right, forward, up, bind[kPelvis].p };
			const V shoulders = bind[kRShoulder].p - bind[kLShoulder].p;
			const bool rightBones = Dot(shoulders, right) >= 0.0f;  // GTA's "R" bones are on his right
			if (static bool loggedFrame = false; !std::exchange(loggedFrame, true)) {
				Log("Steve: CJ's bind pose faces (%.2f %.2f %.2f), up (%.2f %.2f %.2f) in his skin space; his \"right\" shoulder is on his %s", forward.x,
					forward.y, forward.z, up.x, up.y, up.z, Dot(shoulders, right) >= 0.0f ? "right" : "left");
			}
			for (auto& d : delta) {
				d = Then(bodyToSkin, d);  // body space -> world now
			}
			auto height = [&](Joint a_joint) { return Dot(bind[a_joint].p - bind[kPelvis].p, up); };

			// Steve's size and footing: feet a little under the ankles, Minecraft's neck (1.5 blocks
			// up) on CJ's.
			const float feetZ = std::min(height(kRAnkle), height(kLAnkle)) - 0.09f;
			const float scale = std::clamp((height(kNeck) - feetZ) / 1.5f, 0.8f, 1.25f);
			// Minecraft (feet, facing +Z) -> body space (facing +Y, Z up). A proper rotation.
			auto model = [&](float a_x, float a_y, float a_z) { return V{ -a_x * scale, a_z * scale, feetZ + a_y * scale }; };

			struct Limb
			{
				Joint attach, from, to;
				V     pivot;  // model space
				V     rest;   // world direction the part hangs in on its attach bone
				V     aim;    // world direction CJ's limb points
				V     across;
				V     joint;  // world position of the pivot
			};
			auto limb = [&](Joint a_attach, Joint a_from, Joint a_to, V a_pivot) {
				Limb l{ a_attach, a_from, a_to, a_pivot };
				l.rest = Unit(Dir(delta[a_attach], { 0, 0, -1 }), { 0, 0, -1 });
				l.aim = Unit(world[a_to].p - world[a_from].p, l.rest);
				l.across = Unit(Dir(delta[a_attach], { 1, 0, 0 }), { 1, 0, 0 });
				l.joint = Pt(delta[a_attach], a_pivot);
				return l;
			};
			const Limb limbs[proto::kPartCount] = {
				{},
				{},
				{},
				// Each of Steve's limbs follows the one on its own side, whatever GTA calls it.
				limb(kChest, rightBones ? kRShoulder : kLShoulder, rightBones ? kRWrist : kLWrist, model(-5.0f / 16.0f, 22.0f / 16.0f, 0.0f)),
				limb(kChest, rightBones ? kLShoulder : kRShoulder, rightBones ? kLWrist : kRWrist, model(5.0f / 16.0f, 22.0f / 16.0f, 0.0f)),
				limb(kPelvis, rightBones ? kRHip : kLHip, rightBones ? kRAnkle : kLAnkle, model(-1.9f / 16.0f, 12.0f / 16.0f, 0.0f)),
				limb(kPelvis, rightBones ? kLHip : kRHip, rightBones ? kLAnkle : kRAnkle, model(1.9f / 16.0f, 12.0f / 16.0f, 0.0f)),
			};

			a_out.resize(body.verts.size() * 3);
			for (const auto& b : body.batches) {
				const std::uint32_t batchPart = std::min<std::uint32_t>((b.flags >> 8) & 0xF, proto::kPartCount - 1);
				std::uint32_t       part = batchPart;
				for (std::uint32_t i = b.first; i < b.first + b.count; ++i) {
					const auto& v = body.verts[i];
					if ((i - b.first) % 3 == 0) {
						// The bottom of an arm (the hand) ends exactly where the legs start, so
						// Minecraft can file it under a leg: a flat face at the waist out past the
						// legs is an arm's. (Not just "out past the legs": armour legs are wider.)
						part = batchPart;
						if (i + 2 < body.verts.size() && (part == proto::kPartRightLeg || part == proto::kPartLeftLeg)) {
							const auto& v1 = body.verts[i + 1];
							const auto& v2 = body.verts[i + 2];
							const float cx = (v.x + v1.x + v2.x) / 3.0f;
							const float lo = std::min({ v.y, v1.y, v2.y }), hi = std::max({ v.y, v1.y, v2.y });
							if (hi - lo < 0.01f && lo > 0.6f && hi < 0.76f && std::fabs(cx) > 0.27f) {
								part = cx < 0.0f ? proto::kPartRightArm : proto::kPartLeftArm;
							}
						}
					}
					const V     m = model(v.x, v.y, v.z);
					V           w;
					if (part == proto::kPartHead) {
						w = Pt(delta[kHead], m);
					} else if (part >= proto::kPartRightArm) {
						const Limb& l = limbs[part];
						w = l.joint + Swing(Dir(delta[l.attach], m - l.pivot), l.rest, l.aim, l.across);
					} else {
						w = Pt(delta[kChest], m);
					}
					a_out[std::size_t(i) * 3] = w.x;
					a_out[std::size_t(i) * 3 + 1] = w.y;
					a_out[std::size_t(i) * 3 + 2] = w.z;
				}
			}
			return true;
		}
	}

	void Start()
	{
		replaceCJ = IniInt("Steve", "bReplaceCJ", 1) != 0;
		Log("Steve replaces CJ: %s", replaceCJ ? "yes" : "no (GtaCraft.ini [Steve] bReplaceCJ = 0)");
		realTimeShadowHook = safetyhook::create_inline(reinterpret_cast<void*>(0x706BA0), reinterpret_cast<void*>(&RealTimeShadow));
		blobShadowHook = safetyhook::create_inline(reinterpret_cast<void*>(0x707B40), reinterpret_cast<void*>(&BlobShadow));
		Log("Steve: CJ shadow hooks %s/%s", realTimeShadowHook ? "ok" : "FAILED", blobShadowHook ? "ok" : "FAILED");
	}

	void Update(CPlayerPed* a_player, bool a_gtaAnimates, const Vec3* a_avatarFeet)
	{
		(void)a_player;
		gtaAnimates = a_gtaAnimates;
		avatarShown = replaceCJ && St().enabled && a_avatarFeet && !Render::Avatar().batches.empty();
		if (avatarShown) {
			avatarFeet = *a_avatarFeet;
		}

		static std::vector<CEntity*> targets;
		Targets(targets);
		std::vector<RpClump*> want;
		for (CEntity* e : targets) {
			Skeleton sk;
			if (FindSkeleton(e, sk)) {
				want.push_back(e->m_pRwClump);
			}
		}
		if (want.size() != loggedTargets) {
			loggedTargets = static_cast<std::uint32_t>(want.size());
			Log(want.empty() ? "CJ is CJ" : "Steve plays CJ's animations (%u body)", loggedTargets);
		}
		// Every cutscene's make-up (its objects arrive after it starts), to see which object plays CJ
		// where Steve doesn't show.
		// Logged again whenever an object's skeleton comes or goes (they're built after the start).
		static std::uint32_t loggedObjects = 0;
		const unsigned       objects = CCutsceneMgr::ms_running ? std::min<unsigned>(CCutsceneMgr::ms_numCutsceneObjs, 50u) : 0;
		std::uint32_t        signature = objects;
		for (unsigned i = 0; i < objects; ++i) {
			Skeleton sk;
			if (CCutsceneMgr::ms_pCutsceneObjects[i] && FindSkeleton(CCutsceneMgr::ms_pCutsceneObjects[i], sk)) {
				signature |= 0x100u << i % 24;
			}
		}
		if (signature != loggedObjects) {
			loggedObjects = signature;
			if (objects) {
				Log("cutscene '%.8s': %u objects, Steve on %u", CCutsceneMgr::ms_cutsceneName, objects, static_cast<unsigned>(want.size()));
			}
			for (unsigned i = 0; i < objects; ++i) {
				if (CCutsceneObject* o = CCutsceneMgr::ms_pCutsceneObjects[i]) {
					Skeleton sk;
					char     why[512] = "";
					const bool ok = FindSkeleton(o, sk, why, sizeof(why));
					Log("  object %u: model %d, visible %d, skeleton %s%s", i, o->m_nModelIndex, o->bIsVisible ? 1 : 0, ok ? "yes" : "no: ", why);
				}
			}
		}
		for (auto it = hidden.begin(); it != hidden.end();) {
			const bool keep = std::find(want.begin(), want.end(), it->clump) != want.end();
			if (keep) {
				++it;
				continue;
			}
			if (ClumpAlive(it->clump)) {
				Show(*it);
			}
			it = hidden.erase(it);  // gone with its entity: nothing to put back
		}
		for (RpClump* clump : want) {
			Hide(clump);
		}
	}

	bool ShowsAvatar()
	{
		return avatarShown;
	}

	bool WantsDraw()
	{
		return avatarShown || !hidden.empty();
	}

	void SetPlayer(const Vec3* a_feet, float a_yawDeg)
	{
		havePlayer = a_feet != nullptr;
		if (a_feet) {
			playerFeet = *a_feet;
			playerYaw = a_yawDeg;
		}
	}

	bool WantsReflection()
	{
		return WantsDraw() || (replaceCJ && St().enabled && havePlayer && !Render::Body().verts.empty());
	}

	void DrawReflection()
	{
		if (avatarShown || !hidden.empty() || !replaceCJ || !havePlayer) {
			Draw();
			return;
		}
		// First person: Minecraft sends no live model, so its standing snapshot (feet at the origin,
		// facing +Z) is turned the way the player looks. Minecraft's yaw turns +Z to (-sin, cos).
		const auto& body = Render::Body();
		if (body.verts.empty()) {
			return;
		}
		const float yaw = playerYaw * (3.14159265f / 180.0f), c = std::cos(yaw), s = std::sin(yaw);
		const Vec3  feet = McToGta(playerFeet.x, playerFeet.y, playerFeet.z);
		posed.resize(body.verts.size() * 3);
		for (std::size_t i = 0; i < body.verts.size(); ++i) {
			const auto& v = body.verts[i];
			const float x = v.x * c - v.z * s, z = v.x * s + v.z * c;
			posed[i * 3] = float(feet.x) + x;
			posed[i * 3 + 1] = float(feet.y) - z;
			posed[i * 3 + 2] = float(feet.z) + v.y;
		}
		CPlayerPed* player = FindPlayerPed(-1);
		const float light = player ? player->GetLightingTotal() : 1.0f;
		Render::DrawEntity(body, posed.data(), std::clamp(0.35f + 0.65f * light, 0.35f, 1.0f));
	}

	void Draw()
	{
		if (avatarShown) {
			// Relative to the feet in Minecraft axes; GTA is (x, -z, y).
			const auto& avatar = Render::Avatar();
			const Vec3  feet = McToGta(avatarFeet.x, avatarFeet.y, avatarFeet.z);
			posed.resize(avatar.verts.size() * 3);
			for (std::size_t i = 0; i < avatar.verts.size(); ++i) {
				const auto& v = avatar.verts[i];
				posed[i * 3] = float(feet.x) + v.x;
				posed[i * 3 + 1] = float(feet.y) - v.z;
				posed[i * 3 + 2] = float(feet.z) + v.y;
			}
			Render::DrawEntity(avatar, posed.data(), -1.0f);
		}
		if (hidden.empty()) {
			return;
		}
		static std::vector<CEntity*> targets;
		Targets(targets);
		for (CEntity* e : targets) {
			if (std::none_of(hidden.begin(), hidden.end(), [&](const Hidden& h) { return h.clump == e->m_pRwClump; })) {
				continue;  // CJ is still drawn: no second body
			}
			if (Pose(e, posed)) {
				// GTA's own lighting for the ped (sun, shade, interiors).
				const float light = static_cast<CPhysical*>(e)->GetLightingTotal();
				Render::DrawEntity(Render::Body(), posed.data(), std::clamp(0.35f + 0.65f * light, 0.35f, 1.0f));
			}
		}
	}
}
