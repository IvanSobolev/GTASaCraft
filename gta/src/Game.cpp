#include "Game.h"
#include "Arsenal.h"
#include "Away.h"
#include "BlockLights.h"
#include "BlockShadows.h"

#include "Collision.h"
#include "Combat.h"
#include "Dig.h"
#include "Input.h"
#include "Launcher.h"
#include "Link.h"
#include "PathAvoid.h"
#include "Render.h"
#include "Saves.h"
#include "SkyRoof.h"
#include "Shops.h"
#include "Steve.h"
#include "Trains.h"

#include "safetyhook.hpp"

#include "plugin.h"
#include "CCamera.h"
#include "CClock.h"
#include "CCutsceneMgr.h"
#include "CDraw.h"
#include "CFont.h"
#include "CGame.h"
#include "CHud.h"
#include "extensions/ScriptCommands.h"
#include "CMenuManager.h"
#include "CPad.h"
#include "CPlayerPed.h"
#include "CPools.h"
#include "CTimer.h"
#include "CTaskComplexEnterCarAsDriver.h"
#include "CTaskComplexEnterCarAsPassenger.h"
#include "CTaskManager.h"
#include "eTaskType.h"
#include "CTheScripts.h"
#include "CTimeCycle.h"
#include "CWanted.h"
#include "CWaterLevel.h"
#include "CWorld.h"
#include "game_sa/common.h"

namespace gtacraft::Game
{
	namespace
	{
		constexpr float  kDegToRad = 3.14159265f / 180.0f;
		constexpr double kGtaTeleportThreshold = 3.0;  // metres: GTA moved CJ itself (interiors, scripts)
		constexpr float  kSettleSeconds = 0.5f;

		struct Tick
		{
			proto::McState s;
			std::int64_t   at;     // when this tick is placed on our clock (QPC)
			int            slots;  // tick periods since the previous one we saw
		};

		// Connection and handshake.
		bool          mcWasAlive = false;
		std::uint32_t lastMcPid = 0;
		std::uint32_t epoch = 1;
		std::uint32_t teleportSeq = ::GetTickCount() | 1u;  // never matches an ack from an earlier run
		bool          teleportPending = true;
		float         settleTimer = kSettleSeconds;
		float         holdMismatch = 0.0f;
		const char*   takeover = nullptr;
		bool          haveLastSet = false;
		Vec3          lastSetFeet;  // MC coords
		proto::McState mc{};
		bool          haveMc = false;
		std::uint32_t mcDimension = proto::kDimMirror;  // proto::McDimension of Minecraft's player
		std::uint32_t lastDimension = proto::kDimMirror;
		float         crossingWait = 0.0f;           // Minecraft says another dimension, its player not yet off CJ
		constexpr double kCrossedOff = 8.0;          // blocks from CJ: Minecraft's player has come out elsewhere
		constexpr float  kCrossingWaitMax = 3.0f;

		// Things of GTA's we change while Minecraft drives, and put back after.
		bool          controlsTaken = false;
		bool          spraying = false;  // Arsenal::Spray: GTA's fire button is held for CJ
		bool          hudTaken = false;
		bool          savedHud = true;

		// Interpolation of Minecraft's 20 Hz ticks on our clock (see the Skyrim plugin).
		std::deque<Tick>      tickHistory;
		bool                  crossingSettles = false;  // through a portal: no tick of the new dimension yet
		std::array<double, 40> tickDue{};
		std::size_t           tickDueNext = 0;
		bool                  tickDueInit = false;
		double                renderDelayMs = 12.0;
		std::int64_t          lastFrameQpc = 0;
		int                   stampOutliers = 0;

		// Camera.
		float zoom = 0.0f;
		std::uint32_t zoomMode = 0;
		bool  matchFov = true;
		float nearClip = 0.1f;   // blocks; GtaCraft.ini [Camera] fNearClip

		// Getting into a vehicle: GTA's own enter task (walk up, open the door, jack the driver),
		// with GTA holding CJ until he sits or gives up.
		bool  entering = false;
		float enterTimer = 0.0f;

		float waterTimer = 0.0f;
		const char* debugStatus = "starting";

		// GTA's pauses (its menu, saving). Minecraft would go on simulating against collision GTA
		// may shuffle meanwhile (a save tidies up memory) and drop its player: it's told to hold
		// them instead, from the heartbeat thread when GTA stops calling Update altogether, and
		// after a save everything around CJ is sent again from a fresh epoch.
		constexpr double  kStallMs = 150.0;
		std::mutex        skyLock;  // Update and the watchdog both write SkyState
		proto::SkyState   lastSky{};
		std::int64_t      lastUpdateQpc = 0;
		bool              stalled = false;  // the watchdog is holding Minecraft
		std::atomic<bool> sawSave{ false };
		bool              wasPaused = false;

		std::int64_t Qpc()
		{
			LARGE_INTEGER now;
			::QueryPerformanceCounter(&now);
			return now.QuadPart;
		}

		double QpcPerMs()
		{
			static const double perMs = [] {
				LARGE_INTEGER f;
				::QueryPerformanceFrequency(&f);
				return double(f.QuadPart) / 1000.0;
			}();
			return perMs;
		}

		// GTA plays CJ, but the game goes on as normal: Minecraft's HUD stays up (without its hand).
		constexpr const char* kInVehicle = "in a vehicle";
		constexpr const char* kEnteringVehicle = "getting into a vehicle";
		constexpr const char* kPhoneCall = "phone call";
		constexpr const char* kShopping = "a shop's menu";

		// Why GTA keeps CJ this frame (nullptr: Minecraft may drive).
		const char* GtaTakeover(CPlayerPed* a_player)
		{
			if (!St().enabled) {
				return "off (F11)";
			}
			if (a_player->bInVehicle || FindPlayerVehicle(-1, false)) {
				return kInVehicle;
			}
			if (entering) {
				return kEnteringVehicle;
			}
			if (CCutsceneMgr::ms_running) {
				return "cutscene";
			}
			if (TheCamera.m_bWideScreenOn) {
				return "scripted scene";
			}
			if (CWorld::Players[0].m_nPlayerState != PLAYERSTATE_PLAYING) {
				return "wasted or busted";
			}
			if (a_player->m_fHealth <= 0.0f) {
				return "dead";
			}
			// A call answered: GTA's keys hang up and skip through it.
			CTask* phone = a_player->m_pIntelligence ? a_player->m_pIntelligence->m_TaskMgr.m_aSecondaryTasks[TASK_SECONDARY_PARTIAL_ANIM] : nullptr;
			if (a_player->bUsingMobilePhone || (phone && phone->GetId() == TASK_COMPLEX_USE_MOBILE_PHONE)) {
				return kPhoneCall;
			}
			// Shops (the barber, clothes, restaurants): their scripts seat CJ and read GTA's keys.
			if (Shops::MenuOpen()) {
				return kShopping;
			}
			if (Shops::ScriptHolds()) {
				return "script holds CJ";
			}
			return nullptr;
		}

		CTask* EnterTask(CPlayerPed* a_player)
		{
			auto& tasks = a_player->m_pIntelligence->m_TaskMgr;
			CTask* task = tasks.FindActiveTaskByType(TASK_COMPLEX_ENTER_CAR_AS_DRIVER);
			return task ? task : tasks.FindActiveTaskByType(TASK_COMPLEX_ENTER_CAR_AS_PASSENGER);
		}

		// a_request: 1 drive the nearest vehicle, 2 ride in it.
		void UpdateVehicleEntry(CPlayerPed* a_player, int a_request, bool a_puppeting, float a_delta)
		{
			if (!a_player->m_pIntelligence) {
				entering = false;
				return;
			}
			if (entering) {
				enterTimer += a_delta;
				// Seated (GTA's "in a vehicle" takes over from here), or the task ended or stalled.
				if (a_player->bInVehicle || (enterTimer > 0.5f && !EnterTask(a_player)) || enterTimer > 15.0f) {
					entering = false;
				}
				return;
			}
			if (a_request == 0) {
				return;
			}
			if (!a_puppeting) {
				Log("vehicle key: ignored, Minecraft isn't driving CJ");
				return;
			}
			constexpr float kReach = 7.0f;
			const CVector   at = a_player->GetPosition();
			CVehicle*       nearest = nullptr;
			float           best = kReach * kReach;
			auto*           pool = CPools::ms_pVehiclePool;
			for (int i = 0; pool && i < pool->m_nSize; ++i) {
				CVehicle* v = pool->GetAt(i);
				if (!v || !v->CanPedEnterCar()) {
					continue;
				}
				const CVector p = v->GetPosition();
				const float   d = (p.x - at.x) * (p.x - at.x) + (p.y - at.y) * (p.y - at.y) + (p.z - at.z) * (p.z - at.z);
				if (d < best) {
					best = d;
					nearest = v;
				}
			}
			if (!nearest) {
				Log("no vehicle within %.0f m to get into", kReach);
				return;
			}
			CTask* task = a_request == 2 ? static_cast<CTask*>(new CTaskComplexEnterCarAsPassenger(nearest, 0, false))
			                             : static_cast<CTask*>(new CTaskComplexEnterCarAsDriver(nearest));
			a_player->m_pIntelligence->m_TaskMgr.SetTask(task, TASK_PRIMARY_PRIMARY, false);
			entering = true;
			enterTimer = 0.0f;
			Log("getting into vehicle (model %d) as %s, %.1f m away", nearest->m_nModelIndex, a_request == 2 ? "a passenger" : "the driver", std::sqrt(best));
		}

		// Tells the player, in GTA's help box, what Minecraft is up to while it isn't connected:
		// starting, waiting for the first-time Microsoft sign-in, or not set up at all
		// (SkyCraft's Game.cpp's ReportMinecraft).
		void ReportMinecraft(bool a_connected, bool a_inGame, float a_delta)
		{
			static float waited = 0.0f, nextNote = 3.0f;
			static bool  told = false, gaveUp = false, diagnosed = false;
			auto         say = [](const char* a_text) {
				CHud::SetHelpMessage(a_text, true, false, false);
				Log("told the player: %s", a_text);
			};
			if (a_connected) {
				if (told) {
					say("GTASaCraft: Minecraft is ready.");
				}
				waited = 0.0f;
				nextNote = 3.0f;
				told = gaveUp = diagnosed = false;
				return;
			}
			if (!a_inGame || gaveUp) {
				return;
			}
			waited += a_delta;
			if (waited < nextNote) {
				return;
			}
			const auto status = Launcher::GetStatus();
			const bool signIn = status == Launcher::Status::kSignIn;
			// A minute on and still nothing: say which of the ways it can be stuck this is.
			if (!diagnosed && waited > 60.0f && (status == Launcher::Status::kStarting || status == Launcher::Status::kRunning)) {
				diagnosed = true;
				const bool minecraft = Launcher::MinecraftRunning();
				const bool prism = Launcher::PrismRunning();
				Log("Minecraft: not connected after a minute (Minecraft running: %d, Prism Launcher running: %d)", int(minecraft), int(prism));
				say(minecraft ? "GTASaCraft: Minecraft is running but not responding. Please report it with GtaCraft.log and Minecraft's latest.log." :
					prism     ? "GTASaCraft: Minecraft hasn't started yet. Alt-Tab to Prism Launcher: it may still be downloading, or need a sign-in, or show an error." :
								"GTASaCraft: Minecraft closed before connecting. See logs/latest.log in its instance.");
				told = true;
				nextNote = waited + 120.0f;
				return;
			}
			if (waited > (signIn ? 600.0f : 180.0f)) {
				say("GTASaCraft: Minecraft still hasn't connected. See GtaCraft.log.");
				gaveUp = true;
				return;
			}
			const char* note = nullptr;
			switch (status) {
			case Launcher::Status::kSignIn:
				note = "GTASaCraft: setting up Minecraft. Alt-Tab to the Prism window and sign in with your Microsoft account.";
				break;
			case Launcher::Status::kStarting:
			case Launcher::Status::kRunning:
				note = told ? nullptr : "GTASaCraft: starting Minecraft...";
				break;
			case Launcher::Status::kNoLauncher:
				note = "GTASaCraft: Minecraft isn't set up. See [Minecraft] in GtaCraft.ini.";
				gaveUp = true;
				break;
			case Launcher::Status::kFailed:
				note = "GTASaCraft: couldn't start Minecraft. See GtaCraft.log.";
				gaveUp = true;
				break;
			default:
				gaveUp = true;  // the player starts Minecraft themselves
				break;
			}
			if (note) {
				say(note);
				told = true;
			}
			nextNote = waited + 120.0f;
		}

		// Minecraft's crouch is CJ's (SkyCraft's Game.cpp's SyncSneak): GTA's own duck, so peds take him
		// the way they take his crouching (harder to spot, a smaller target) and a knife from behind
		// can be a stealth kill. TASK_TOGGLE_DUCK is what a script ducks him with; sent whenever the
		// two disagree, and again after a moment if GTA didn't take it (mid-jump, say).
		void SyncDuck(CPlayerPed* a_player, bool a_want, float a_delta)
		{
			static float retry = 0.0f;
			static int   logged = 0;
			retry -= a_delta;
			const bool ducking = a_player->bIsDucking;
			if (ducking == a_want || retry > 0.0f || a_player->bInVehicle || a_player->m_fHealth <= 0.0f) {
				return;
			}
			plugin::Command<0x04EB>(CPools::GetPedRef(a_player), a_want ? 1 : 0);  // TASK_TOGGLE_DUCK
			retry = 0.3f;
			if (logged < 6) {
				++logged;
				Log("duck: Minecraft %s crouching, CJ %s ducking: toggled", a_want ? "is" : "isn't", ducking ? "was" : "wasn't");
			}
		}

		// MC look -> GTA world direction.
		CVector Forward(float a_yawDeg, float a_pitchDeg)
		{
			const float y = a_yawDeg * kDegToRad, p = a_pitchDeg * kDegToRad;
			return CVector(-std::sin(y) * std::cos(p), -std::cos(y) * std::cos(p), -std::sin(p));
		}

		CVector Cross(const CVector& a, const CVector& b)
		{
			return CVector(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
		}

		CVector Normalized(const CVector& a)
		{
			const float l = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
			return l > 1e-6f ? CVector(a.x / l, a.y / l, a.z / l) : CVector(0.0f, 0.0f, 1.0f);
		}

		// Puts GTA's camera at a_eye looking along a_front, after GTA's own camera has run for
		// this frame, so nothing of GTA's overrides it before the frame is drawn. Everything that
		// reads the camera is fed: RenderWare's camera frame (what's drawn), the camera matrix and
		// its derived view matrix and frustum (culling, streaming, LODs, sound), and the active
		// camera's source/front (anything asking "where does the camera look").
		void ApplyCamera(const CVector& a_eye, const CVector& a_front, float a_yawDeg, float a_rollDeg, float a_fovDeg)
		{
			// Right from the yaw, not cross(front, worldUp): that degenerates looking straight
			// up/down (pitch is clamped to exactly +-90), freezing the view's rotation there.
			const float yr = a_yawDeg * kDegToRad;
			CVector right(-std::cos(yr), std::sin(yr), 0.0f);
			CVector up = Normalized(Cross(right, a_front));
			if (a_rollDeg != 0.0f) {
				const float r = a_rollDeg * kDegToRad, c = std::cos(r), s = std::sin(r);
				const CVector r2(right.x * c + up.x * s, right.y * c + up.y * s, right.z * c + up.z * s);
				up = Normalized(Cross(r2, a_front));
				right = r2;
			}
			// GTA's camera convention: "right" is the screen's left (RenderWare is right-handed).
			const CVector left(-right.x, -right.y, -right.z);

			auto fill = [&](CMatrix& m) {
				m.right = left;
				m.up = a_front;  // CMatrix "up" is forward
				m.at = up;       // CMatrix "at" is up
				m.pos = a_eye;
			};
			fill(TheCamera.m_mCameraMatrix);
			if (TheCamera.m_matrix) {
				fill(*TheCamera.m_matrix);
			} else {
				TheCamera.m_placement.m_vPosn = a_eye;
			}
			TheCamera.m_vecGameCamPos = a_eye;
			CCam& cam = TheCamera.m_aCams[TheCamera.m_nActiveCam];
			cam.m_vecSource = a_eye;
			cam.m_vecFront = a_front;
			cam.m_vecUp = up;

			if (matchFov && a_fovDeg > 1.0f) {
				// GTA's FOV is horizontal over its aspect ratio; Minecraft's is vertical.
				const float aspect = CDraw::ms_fAspectRatio > 0.1f ? CDraw::ms_fAspectRatio : 4.0f / 3.0f;
				const float gtaFov = 2.0f * std::atan(std::tan(a_fovDeg * 0.5f * kDegToRad) * aspect) / kDegToRad;
				cam.m_fFOV = gtaFov;
				CDraw::SetFOV(gtaFov);
			}

			// GTA moves its near clip plane about (ImproveNearClip, SetNearClipBasedOnPedCollision)
			// as its own camera behind CJ, unseen, nears walls and peds: down to a few centimetres.
			// The depth buffer then can't tell apart things a couple of centimetres apart even close
			// by, and the holes dug into the ground flicker. One fixed plane, Minecraft-like.
			CDraw::ms_fNearClipZ = nearClip;
			if (TheCamera.m_pRwCamera) {
				RwCameraSetNearClipPlane(TheCamera.m_pRwCamera, nearClip);
				if (RwFrame* frame = RwCameraGetFrame(TheCamera.m_pRwCamera)) {
					RwMatrix* m = RwFrameGetMatrix(frame);
					m->right = { left.x, left.y, left.z };
					m->up = { up.x, up.y, up.z };
					m->at = { a_front.x, a_front.y, a_front.z };
					m->pos = { a_eye.x, a_eye.y, a_eye.z };
					m->flags = rwMATRIXTYPEORTHONORMAL;
					RwFrameUpdateObjects(frame);
				}
			}
			TheCamera.CalculateDerivedValues(false, true);
		}

		void TakeControls(bool a_take)
		{
			CPad* pad = CPad::GetPad(0);
			if (!pad) {
				return;
			}
			// Not DisablePlayerControls: with it set GTA treats the player as busy, hiding the
			// entrance markers and closing its doorways. GTA's keyboard input never arrives while
			// Minecraft drives (Input swallows it); only the mouse reaches it, through DirectInput,
			// and these switch off what the mouse does to CJ. Each is restored unless a script
			// changed it meanwhile (then the script's value stands).
			char* const flags[] = { &pad->bDisablePlayerFireWeapon, &pad->bDisablePlayerFireWeaponWithL1, &pad->bDisablePlayerCycleWeapon,
				&pad->bDisablePlayerJump, &pad->bDisablePlayerDuck, &pad->bDisablePlayerEnterCar };
			static char saved[std::size(flags)]{};
			static char written[std::size(flags)]{};
			if (a_take) {
				for (std::size_t i = 0; i < std::size(flags); ++i) {
					if (!controlsTaken || *flags[i] != written[i]) {
						saved[i] = *flags[i];
					}
					// Firing stays on while CJ sprays for Minecraft (flags[0]: his fire button).
					*flags[i] = written[i] = (i == 0 && spraying) ? 0 : 1;
				}
				controlsTaken = true;
			} else if (controlsTaken) {
				for (std::size_t i = 0; i < std::size(flags); ++i) {
					*flags[i] = saved[i];
				}
				controlsTaken = false;
			}
		}

		void TakeHud(bool a_take)
		{
			if (a_take) {
				// Minecraft's HUD replaces GTA's. Through the menu's "Show HUD", not the scripts'
				// switch (CTheScripts::bDisplayHud): missions set that one themselves, and the 3D
				// markers they place go with it.
				if (!hudTaken) {
					savedHud = FrontEndMenuManager.m_bPrefsShowHud;
					hudTaken = true;
				}
				FrontEndMenuManager.m_bPrefsShowHud = false;
			} else if (hudTaken) {
				FrontEndMenuManager.m_bPrefsShowHud = savedHud;
				hudTaken = false;
			}
		}

		// The light GTA's sky gives this frame, the way it lights its peds and objects: its time cycle's
		// ambient plus the sun's directional light, per channel (the hour, the weather, sunsets'
		// colour, an interior's own light), 1 at a clear noon (SkyCraft's WorldRender.cpp lights
		// Minecraft's blocks with Skyrim's ambient the same way). Returns how bright it is, 0-1.
		float SkyLight(float* a_tint)
		{
			const auto& c = CTimeCycle::m_CurrentColours;
			float       amb[3] = { c.m_fAmbientRed_Obj, c.m_fAmbientGreen_Obj, c.m_fAmbientBlue_Obj };
			float       dir[3] = { c.m_fDirectionalRed, c.m_fDirectionalGreen, c.m_fDirectionalBlue };
			for (int i = 0; i < 3; ++i) {
				// The colour sets are 0-1; a set read as 0-255 would blind everything.
				amb[i] = amb[i] > 2.0f ? amb[i] / 255.0f : amb[i];
				dir[i] = dir[i] > 2.0f ? dir[i] / 255.0f : dir[i];
			}
			constexpr float kNoon = 1.2f;  // ambient ~0.5 + the sun ~1.0 * 0.7 on a clear day
			// GTA's ambient light for peds and cars stays high at night (0.5 against 0.8 by day): its
			// buildings go dark by their own night colours instead. Minecraft's sky light follows
			// those, fading with GTA's clock (not in interiors, which GTA lights the same all day).
			const float hour = float(CClock::ms_nGameClockHours) + float(CClock::ms_nGameClockMinutes) / 60.0f;
			auto        smooth = [](float a_lo, float a_hi, float a_v) {
				const float t = std::clamp((a_v - a_lo) / (a_hi - a_lo), 0.0f, 1.0f);
				return t * t * (3.0f - 2.0f * t);
			};
			const float day = smooth(5.0f, 7.0f, hour) * (1.0f - smooth(19.5f, 21.5f, hour));
			const float night = CGame::currArea == 0 ? 0.6f + 0.4f * day : 1.0f;
			float       sum = 0.0f;
			for (int i = 0; i < 3; ++i) {
				a_tint[i] = std::clamp((amb[i] + dir[i] * 0.7f) / kNoon * night, 0.06f, 1.25f);
				sum += a_tint[i];
			}
			static DWORD nextLog = 0;
			if (::GetTickCount() >= nextLog) {
				nextLog = ::GetTickCount() + 60000;
				Log("sky light %.2f %.2f %.2f (ambient %.2f %.2f %.2f, sun %.2f %.2f %.2f) at %02d:%02d", a_tint[0], a_tint[1], a_tint[2], amb[0], amb[1], amb[2], dir[0],
					dir[1], dir[2], int(CClock::ms_nGameClockHours), int(CClock::ms_nGameClockMinutes));
			}
			return std::clamp(sum / 3.0f, 0.0f, 1.0f);
		}

		void SendWater(const Vec3& a_feetMc)
		{
			proto::WaterGrid grid{};
			constexpr int n = static_cast<int>(proto::kWaterGridSize);
			grid.originX = static_cast<std::int32_t>(std::floor(a_feetMc.x)) - n / 2;
			grid.originZ = static_cast<std::int32_t>(std::floor(a_feetMc.z)) - n / 2;
			grid.worldId = St().worldId;
			for (int z = 0; z < n; ++z) {
				for (int x = 0; x < n; ++x) {
					const float gx = float(grid.originX + x) + 0.5f;
					const float gy = -(float(grid.originZ + z) + 0.5f);
					float       level = 0.0f;
					const bool  water = CWaterLevel::GetWaterLevelNoWaves(gx, gy, float(a_feetMc.y), &level);
					grid.surface[z * n + x] = water ? level : proto::kNoWater;
				}
			}
			Link::Get().WriteWaterGrid(grid);
		}

		// Feet and eye for this frame, interpolated between Minecraft's ticks on our own clock.
		void Interpolate(Vec3& a_feet, Vec3& a_eye, float& a_bobPhase, float& a_bobAmount)
		{
			a_feet = { mc.x, mc.y, mc.z };
			a_eye = { mc.eyeX, mc.eyeY, mc.eyeZ };
			a_bobPhase = mc.bobPhase;
			a_bobAmount = mc.bobAmount;
			if (mc.tickQpc == 0 || mc.tickMs <= 0.0f) {
				return;
			}
			// Through a portal: the ticks are still the other dimension's until Minecraft's next one, and
			// CJ would be put back there. Its rendered feet are already right.
			if (crossingSettles) {
				const double dx = mc.curX - mc.x, dy = mc.curY - mc.y, dz = mc.curZ - mc.z;
				if (dx * dx + dy * dy + dz * dz > 16.0) {
					return;
				}
				crossingSettles = false;
				tickHistory.clear();
			}
			const double       qpcPerMs = QpcPerMs();
			const std::int64_t period = std::max<std::int64_t>(1, std::llround(double(mc.tickMs) * qpcPerMs));
			const std::int64_t now = Qpc();
			if (tickHistory.empty() || tickHistory.back().s.tickQpc != mc.tickQpc) {
				if (!tickHistory.empty() && mc.tickQpc < tickHistory.back().s.tickQpc) {
					tickHistory.clear();  // Minecraft restarted
				} else if (!tickHistory.empty()) {
					// Teleported: nothing to interpolate across (CJ would sweep through the world).
					const auto&  b = tickHistory.back().s;
					const double dx = mc.prevX - b.curX, dy = mc.prevY - b.curY, dz = mc.prevZ - b.curZ;
					if (dx * dx + dy * dy + dz * dz > 4.0) {
						tickHistory.clear();
					}
				}
				Tick tick{ mc, mc.tickQpc, 1 };
				if (!tickHistory.empty()) {
					auto&              last = tickHistory.back();
					const std::int64_t n = std::llround(double(mc.tickQpc - last.at) / double(period));
					const std::int64_t err = mc.tickQpc - (last.at + n * period);
					if (n == 0 && last.slots >= 2) {
						last.at -= period;
						last.slots -= 1;
						tick.at = last.at + period;
					} else if (n >= 1 && n <= 10 && std::llabs(err) < period * 3 / 10) {
						tick.at = last.at + n * period + err / 16;  // the rhythm is exact; the stamps are noisy
						tick.slots = static_cast<int>(n);
						stampOutliers = 0;
					} else if (n <= 10 && ++stampOutliers < 3) {
						tick.slots = static_cast<int>(std::max<std::int64_t>(n, 1));
						tick.at = last.at + tick.slots * period;
					} else {
						stampOutliers = 0;
					}
				}
				if (lastFrameQpc != 0) {
					if (!tickDueInit) {
						tickDue.fill(renderDelayMs - 1.0);
						tickDueInit = true;
					}
					const double dueMs = double(lastFrameQpc - tick.at) / qpcPerMs;
					if (dueMs < 30.0) {
						tickDue[tickDueNext++ % tickDue.size()] = dueMs;
					}
				}
				tickHistory.push_back(tick);
				if (tickHistory.size() > 8) {
					tickHistory.pop_front();
				}
			}
			// Render a little in the past so the next tick has always arrived: interpolation only.
			const double frameMs = lastFrameQpc != 0 ? double(now - lastFrameQpc) / qpcPerMs : 0.0;
			lastFrameQpc = now;
			if (tickDueInit) {
				const double target = std::clamp(*std::max_element(tickDue.begin(), tickDue.end()) + 1.0, 4.0, 30.0);
				const double dt = std::min(frameMs, 100.0) / 1000.0;
				renderDelayMs = target > renderDelayMs ? std::min(target, renderDelayMs + 20.0 * dt) : std::max(target, renderDelayMs - 2.0 * dt);
			}
			const std::int64_t renderQpc = now - std::llround(renderDelayMs * qpcPerMs);
			std::size_t        i = 0;
			for (std::size_t k = tickHistory.size(); k-- > 0;) {
				if (tickHistory[k].at <= renderQpc) {
					i = k;
					break;
				}
			}
			const Tick&  tick = tickHistory[i];
			const Tick*  next = i + 1 < tickHistory.size() ? &tickHistory[i + 1] : nullptr;
			const double ticks = double(renderQpc - tick.at) / double(period);
			const double t = std::clamp(ticks, 0.0, 1.0);
			const auto&  s = tick.s;
			a_feet = { s.prevX + (s.curX - s.prevX) * t, s.prevY + (s.curY - s.prevY) * t, s.prevZ + (s.curZ - s.prevZ) * t };
			double eyeHeight = s.tickEyeO + (s.tickEye - s.tickEyeO) * t;
			a_bobPhase = -(s.walkDist + (s.walkDist - s.walkDistO) * static_cast<float>(t));
			a_bobAmount = s.bobO + (s.bob - s.bobO) * static_cast<float>(t);
			if (ticks > 1.0 && next) {
				const auto&  n = next->s;
				const double gap = double(next->at - (tick.at + period));
				const double u = gap > 0.0 ? std::clamp(double(renderQpc - (tick.at + period)) / gap, 0.0, 1.0) : 1.0;
				a_feet = { s.curX + (n.prevX - s.curX) * u, s.curY + (n.prevY - s.curY) * u, s.curZ + (n.prevZ - s.curZ) * u };
				eyeHeight = s.tickEye + (n.tickEyeO - s.tickEye) * u;
				const float endPhase = -(s.walkDist + (s.walkDist - s.walkDistO));
				a_bobPhase = endPhase + (-n.walkDist - endPhase) * static_cast<float>(u);
				a_bobAmount = s.bob + (n.bobO - s.bob) * static_cast<float>(u);
			}
			a_eye = { a_feet.x, a_feet.y + eyeHeight, a_feet.z };
		}
	}

	namespace
	{
		safetyhook::InlineHook cameraPedsHook, checkPedsHook, updatePadsHook;

		// The right mouse button is Minecraft's (use: draw the bow, place, eat). Through
		// DirectInput GTA would also read it as its target button and aim whatever CJ holds: its
		// crosshair, the camera's or the sniper's scope. Aiming comes from Minecraft instead
		// (proto::kEvAimAt, Combat.cpp).
		void __cdecl UpdatePads()
		{
			updatePadsHook.ccall<void>();
			if (controlsTaken) {
				if (CPad* pad = CPad::GetPad(0)) {
					pad->NewState.RightShoulder1 = 0;
					pad->OldState.RightShoulder1 = 0;
					if (spraying) {
						pad->NewState.ButtonCircle = 255;  // fire: CJ sprays (Arsenal::Spray)
					}
				}
			}
		}

		// GTA's camera makes peds between it and CJ invisible so it doesn't clip into them. While
		// Minecraft has the camera, GTA's own camera (still behind CJ, unseen) would hide the
		// peds next to the player for nothing.
		bool __cdecl CheckCameraCollisionPeds(int a_sx, int a_sy, CVector* a_pos, CVector* a_dir, float* a_dist)
		{
			if (St().puppeting) {
				return false;
			}
			return cameraPedsHook.ccall<bool>(a_sx, a_sy, a_pos, a_dir, a_dist);
		}

		bool __cdecl CheckPeds(CVector* a_pos, CVector* a_dir, float* a_dist)
		{
			if (St().puppeting) {
				return false;
			}
			return checkPedsHook.ccall<bool>(a_pos, a_dir, a_dist);
		}
	}

	void Start()
	{
		cameraPedsHook = safetyhook::create_inline(reinterpret_cast<void*>(0x415320), reinterpret_cast<void*>(&CheckCameraCollisionPeds));
		checkPedsHook = safetyhook::create_inline(reinterpret_cast<void*>(0x4154A0), reinterpret_cast<void*>(&CheckPeds));
		updatePadsHook = safetyhook::create_inline(reinterpret_cast<void*>(0x541DD0), reinterpret_cast<void*>(&UpdatePads));
		Log("pads hook %s", updatePadsHook ? "ok" : "FAILED");
		Combat::Install();
		Arsenal::Install();
		matchFov = IniInt("Camera", "bMatchMinecraftFov", 1) != 0;
		nearClip = std::clamp(IniFloat("Camera", "fNearClip", 0.1f), 0.02f, 1.0f);
		St().showDebug = IniInt("Debug", "bShowDebugText", 0) != 0;
		Steve::Start();
		Collision::Get().Start();
		Dig::Install();
		Saves::Install();
		Away::Install();
		Launcher::StartMinecraft();
	}

	void Update()
	{
		auto& st = St();
		auto& link = Link::Get();
		if (!link.Valid()) {
			return;
		}
		static std::int64_t lastQpc = Qpc();
		const std::int64_t  nowQpc = Qpc();
		const float         delta = std::clamp(float(double(nowQpc - lastQpc) / QpcPerMs() / 1000.0), 0.0f, 0.25f);
		lastQpc = nowQpc;
		link.Heartbeat();
		Render::Pump();
		bool stalledBefore;
		{
			std::scoped_lock guard(skyLock);
			lastUpdateQpc = nowQpc;
			stalledBefore = std::exchange(stalled, false);
		}

		CPlayerPed* player = FindPlayerPed(-1);
		if (!player) {
			debugStatus = "no player";
			return;
		}

		const bool mcAlive = link.McAlive();
		haveMc = mcAlive && link.ReadMcState(mc);
		const auto mcPid = link.McPid();
		const bool newMcProcess = mcAlive && mcPid != 0 && mcPid != lastMcPid;
		if (mcAlive) {
			lastMcPid = mcPid;
		}
		if (mcAlive && (!mcWasAlive || newMcProcess)) {
			// Minecraft (re)connected: all collision again from a fresh epoch, and its player put
			// where CJ is.
			Log("Minecraft connected (pid %u)", mcPid);
			Arsenal::Resend();
			link.ResetOverlay();
			Render::ClearWorld();
			settleTimer = kSettleSeconds;
			++epoch;
			Collision::Get().Reset(epoch);
			teleportPending = true;
			tickHistory.clear();
		}
		mcWasAlive = mcAlive;
		st.mcInWorld = haveMc && (mc.flags & proto::kMcInWorld);
		ReportMinecraft(haveMc, gGameState == 9, delta);  // 9: GS_PLAYING_GAME
		const bool screenOpen = haveMc && (mc.flags & proto::kMcScreenOpen);
		if (screenOpen && !st.mcScreenOpen) {
			st.cursorX = st.viewportW / 2;
			st.cursorY = st.viewportH / 2;
		}
		st.mcScreenOpen = screenOpen;
		if (haveMc && mc.sensitivity > 0.0f) {
			st.sensitivity = mc.sensitivity;
		}
		st.mcGuiScale = haveMc ? static_cast<int>(mc.guiScale) : 0;

		const bool menu = FrontEndMenuManager.m_bMenuActive;
		if (menu && !st.gtaMenuOpen) {
			Input::ReleaseAll();
		}
		st.gtaMenuOpen = menu;

		// Back from a pause that saved the game: GTA may have dropped and reloaded collision
		// around CJ meanwhile, so resync as for an area change (Minecraft holds until ground).
		if (FrontEndMenuManager.m_bSaveMenuActive) {
			sawSave = true;
		}
		const bool paused = menu || CTimer::m_UserPause || (CTimer::m_CodePause && !Saves::Holding());  // our hold: collision goes on
		if (paused || stalledBefore) {
			wasPaused = true;
		} else if (std::exchange(wasPaused, false) && sawSave.exchange(false)) {
			Log("GTA saved; resyncing Minecraft");
			++epoch;
			Collision::Get().Reset(epoch);
			teleportPending = true;
			settleTimer = kSettleSeconds;
			haveLastSet = false;
		}

		// World identity: GTA's interiors are areas of one map. A change wipes MC's collision.
		const std::uint32_t worldId = 0x47544100u | static_cast<std::uint32_t>(CGame::currArea & 0xFF);
		if (worldId != st.worldId) {
			Log("area %d", CGame::currArea);
			st.worldId = worldId;
			Dig::SetWorld(worldId);
			++epoch;
			Collision::Get().Reset(epoch);
			teleportPending = true;
			settleTimer = kSettleSeconds;
		}

		const float   baseOffset = player->GetDistanceFromCentreOfMassToBaseOfModel();
		const CVector gtaPos = player->GetPosition();
		const Vec3    current = GtaToMc(gtaPos.x, gtaPos.y, gtaPos.z - baseOffset);

		// GTA moved CJ itself (entering an interior, a mission script, the hospital).
		if (haveLastSet) {
			const double dx = current.x - lastSetFeet.x, dy = current.y - lastSetFeet.y, dz = current.z - lastSetFeet.z;
			if (dx * dx + dy * dy + dz * dz > kGtaTeleportThreshold * kGtaTeleportThreshold) {
				Log("GTA moved CJ (%.1f m); resyncing Minecraft", std::sqrt(dx * dx + dy * dy + dz * dz));
				teleportPending = true;
				haveLastSet = false;
			}
		}

		// Minecraft's player in the Nether or the End: GTA's world is hidden around it (Away.cpp), and
		// none of it goes to Minecraft. Between dimensions (no world open) it stays as it was.
		if (haveMc && st.mcInWorld) {
			// Through a portal, Minecraft may for a moment still give where its player went in (where CJ
			// is) with the new dimension: taken once that has moved off CJ (or after a few seconds, for
			// an exit right by the entrance). Taken at once, GTA would put CJ (or his car) there, in the
			// wrong world, and send Minecraft's player back to him.
			if (mc.dimension != mcDimension) {
				const double gx = mc.x - current.x, gy = mc.y - current.y, gz = mc.z - current.z;
				crossingWait += delta;
				if (gx * gx + gy * gy + gz * gz > kCrossedOff * kCrossedOff || crossingWait > kCrossingWaitMax) {
					Log("Minecraft's player is through a portal (dimension %u, %.1f s after it said so)", mc.dimension, crossingWait);
					mcDimension = mc.dimension;
					crossingWait = 0.0f;
				}
			} else {
				crossingWait = 0.0f;
			}
		} else if (!mcAlive) {
			mcDimension = proto::kDimMirror;
		}
		if (mcDimension != lastDimension) {
			lastDimension = mcDimension;
			++epoch;
			Collision::Get().Reset(epoch);  // nothing of GTA's there; all of it again when back
			settleTimer = kSettleSeconds;
		}
		const Vec3 mcFeet{ mc.x, mc.y, mc.z };
		if (Away::Update(player, mcDimension, haveMc && st.mcInWorld ? &mcFeet : nullptr, delta) && haveMc && !player->bInVehicle) {
			// CJ on foot goes through the portal with Minecraft's player now: left where he was, he'd
			// read as moved by GTA, and Minecraft's player would be sent back to that spot.
			crossingSettles = true;
			tickHistory.clear();
			const Vec3 g = McToGta(mcFeet.x, mcFeet.y, mcFeet.z);
			player->SetPosn(CVector(float(g.x), float(g.y), float(g.z) + baseOffset));
			lastSetFeet = mcFeet;
			haveLastSet = true;
		}

		UpdateVehicleEntry(player, std::exchange(st.vehicleRequest, 0), st.puppeting, delta);
		const char* takeoverNow = GtaTakeover(player);
		if ((takeoverNow != nullptr) != (takeover != nullptr)) {
			Log(takeoverNow ? "GTA takes CJ (%s)" : "GTA hands CJ back%s", takeoverNow ? takeoverNow : "");
			if (!takeoverNow) {
				teleportPending = true;  // Minecraft picks up wherever GTA left CJ
			}
			haveLastSet = false;
		}
		takeover = takeoverNow;

		if (teleportPending && !takeover) {
			++teleportSeq;
			teleportPending = false;
			Combat::IgnoreHurt(2000);
			st.yaw = HeadingToMcYaw(player->m_fHeadingCurrent);
			st.pitch = 0.0f;
			st.lookInitialized = true;
		}

		// Mouse look with Minecraft's own formula, integrated here so the camera has no added
		// latency (Minecraft takes its look from us).
		Input::PerFrame();
		float dx = 0.0f, dy = 0.0f;
		Input::ConsumeLook(dx, dy);
		if (!st.lookInitialized) {
			st.yaw = HeadingToMcYaw(player->m_fHeadingCurrent);
			st.pitch = 0.0f;
			st.lookInitialized = true;
		}
		if (!st.mcScreenOpen && !st.gtaMenuOpen) {
			const float s = st.sensitivity * 0.6f + 0.2f;
			const float factor = s * s * s * 8.0f * 0.15f;
			st.yaw = std::fmod(st.yaw + dx * factor, 360.0f);
			if (st.yaw < 0.0f) {
				st.yaw += 360.0f;
			}
			st.pitch = std::clamp(st.pitch + dy * factor, -90.0f, 90.0f);
		}

		// Minecraft holds its player after a teleport until our ground has arrived around it. If
		// it's holding somewhere CJ isn't, that ground never comes: send it to CJ again.
		const bool arriving = haveMc && st.mcInWorld && mc.teleportAck != teleportSeq && !takeover;
		if (arriving) {
			const double gx = current.x - mc.x, gy = current.y - mc.y, gz = current.z - mc.z;
			holdMismatch = gx * gx + gy * gy + gz * gz > 64.0 ? holdMismatch + delta : 0.0f;
			if (holdMismatch > 1.0f) {
				Log("Minecraft is waiting away from CJ; teleporting it again");
				teleportPending = true;
				holdMismatch = 0.0f;
			}
		} else {
			holdMismatch = 0.0f;
		}

		const bool puppet = haveMc && st.mcInWorld && mc.teleportAck == teleportSeq && !takeover;
		if (puppet != st.puppeting) {
			Log("puppet %s", puppet ? "on (Minecraft drives CJ)" : "off");
			if (!puppet) {
				Input::ReleaseAll();
			}
		}
		st.puppeting = puppet;
		// While GTA has CJ (the script fading in after a load) Minecraft is told to wait and never
		// arrives; the script can't let go of him while our hold pauses it: its world being open is
		// enough then, and the teleport follows when GTA hands CJ back.
		Saves::Hold(mcAlive && haveMc, haveMc ? mc.loadAck : 0u, haveMc && st.mcInWorld && (mc.teleportAck == teleportSeq || takeover), delta);
		st.mcCrosshair = puppet && mc.cameraMode == 0 && !st.mcScreenOpen;
		st.dayLight = SkyLight(st.skyTint);
		if (Away::Active()) {
			// No GTA sky there: Minecraft lights its blocks itself (State::mcAmbient), and its block
			// lights glow on GTA's peds and cars as at night.
			st.skyTint[0] = st.skyTint[1] = st.skyTint[2] = 1.0f;
			st.dayLight = 0.2f;
		}
		spraying = Arsenal::Spray(player, puppet && (mc.flags & proto::kMcSpraying) && !st.mcScreenOpen);
		// Arriving too: GTA has CJ only for a moment (a doorway), and would fire his gun at a click.
		TakeControls(puppet || arriving);
		st.hudOnly = st.mcInWorld && (takeover == kInVehicle || takeover == kEnteringVehicle || takeover == kPhoneCall);
		TakeHud((puppet || st.hudOnly) && st.mcInWorld && !menu);  // the menu shows (and saves) the player's own setting
		debugStatus = !mcAlive ? "waiting for Minecraft" : !st.mcInWorld ? "Minecraft has no world open" : takeover ? takeover : arriving ? "Minecraft is arriving" : "Minecraft drives";

		// Minecraft's health is the real one whenever its player is in the world, also while GTA has
		// CJ (driving, on the phone, a cutscene): a crash then hurts the Minecraft player, by its
		// rules (none in creative).
		Combat::PerFrame(player, haveMc && st.mcInWorld, puppet, haveMc && (mc.flags & proto::kMcDead), delta);
		st.mcSneaking = puppet && (mc.flags & proto::kMcSneaking) && !st.mcScreenOpen;
		SyncDuck(player, st.mcSneaking, delta);  // let go of the duck too when GTA takes CJ back
		if (puppet) {
			Combat::TrainBody(player, mc.flags);
		}
		Arsenal::PerFrame(player, haveMc && st.mcInWorld && !(mc.flags & proto::kMcDead), Saves::Holding());
		Shops::PerFrame(player, haveMc && st.mcInWorld && !(mc.flags & proto::kMcDead), delta);

		if (puppet) {
			Vec3  feet, eye;
			float bobPhase = 0.0f, bobAmount = 0.0f;
			Interpolate(feet, eye, bobPhase, bobAmount);

			// CJ stands where Minecraft's player is, facing its way. GTA's physics gets no say.
			const Vec3 g = McToGta(feet.x, feet.y, feet.z);
			player->SetPosn(CVector(float(g.x), float(g.y), float(g.z) + baseOffset));
			// His speed is Minecraft's, though: GTA's doorways without a marker only take a
			// player walking into them. (GTA's speed is per 1/50 s step; its physics moving him by
			// it is undone by the next SetPosn.)
			CVector speed(0.0f, 0.0f, 0.0f);
			const double jx = feet.x - lastSetFeet.x, jy = feet.y - lastSetFeet.y, jz = feet.z - lastSetFeet.z;
			const bool   jumped = haveLastSet && jx * jx + jy * jy + jz * jz > 4.0;  // a teleport, not a step
			if (jumped) {
				Combat::IgnoreHurt(1500);  // GTA would land him from the jump as a fall
			}
			if (haveLastSet && !jumped && CTimer::ms_fTimeStep > 0.01f) {
				const Vec3  last = McToGta(lastSetFeet.x, lastSetFeet.y, lastSetFeet.z);
				const float k = 1.0f / CTimer::ms_fTimeStep;
				speed = CVector(std::clamp(float(g.x - last.x) * k, -1.0f, 1.0f), std::clamp(float(g.y - last.y) * k, -1.0f, 1.0f),
					std::clamp(float(g.z - last.z) * k, -1.0f, 1.0f));
			}
			player->m_vecMoveSpeed = speed;
			player->m_vecTurnSpeed = CVector(0.0f, 0.0f, 0.0f);
			const float heading = McYawToHeading(st.yaw);
			player->m_fHeadingCurrent = heading;
			player->m_fHeadingGoal = heading;
			player->SetHeading(heading);
			lastSetFeet = feet;
			haveLastSet = true;

			// Minecraft's walk bob as a camera offset: sway sideways, lift, and dip the view.
			const float   phase = bobPhase * 3.14159265f;
			const float   side = -std::sin(phase) * bobAmount * 0.5f;
			const float   lift = std::fabs(std::cos(phase) * bobAmount);
			const float   bobPitchDeg = std::fabs(std::cos(phase - 0.2f) * bobAmount) * 5.0f;
			const float   bobRollDeg = std::sin(phase) * bobAmount * 3.0f;
			const float   yawRad = st.yaw * kDegToRad;
			const CVector rightFlat(-std::cos(yawRad), std::sin(yawRad), 0.0f);
			const Vec3    eg = McToGta(eye.x, eye.y, eye.z);
			CVector       eyePos(float(eg.x) + rightFlat.x * side, float(eg.y) + rightFlat.y * side, float(eg.z) + lift);

			// Minecraft's F5 camera: behind, or in front looking back, pulled in wherever its own
			// zoom collision stopped it (its blocks and our triangles).
			const bool  mirrored = mc.cameraMode == 2;
			const float camYaw = mirrored ? st.yaw + 180.0f : st.yaw;
			const float lookPitch = mirrored ? -st.pitch : st.pitch;
			const bool  detached = mc.cameraMode != 0 && mc.cameraDistance > 0.0f;
			if (!detached || zoomMode != mc.cameraMode || mc.cameraDistance < zoom) {
				zoom = detached ? mc.cameraDistance : 0.0f;
			} else {
				zoom += (mc.cameraDistance - zoom) * (1.0f - std::exp(-delta / 0.2f));
			}
			zoomMode = mc.cameraMode;
			if (detached) {
				const CVector f = Forward(camYaw, lookPitch);
				eyePos = CVector(eyePos.x - f.x * zoom, eyePos.y - f.y * zoom, eyePos.z - f.z * zoom);
			}
			// First person: Minecraft draws the hand; CJ would fill the view. Third person:
			// Minecraft's own model of its player stands there instead (CJ until it arrives).
			const bool thirdPerson = mc.cameraMode != 0;
			Steve::SetPlayer(&feet, st.yaw);
			Steve::Update(player, false, thirdPerson ? &feet : nullptr);
			player->bDontRender = !thirdPerson || Steve::ShowsAvatar();
			if (!st.gtaMenuOpen) {
				ApplyCamera(eyePos, Forward(camYaw, lookPitch + bobPitchDeg), camYaw, bobRollDeg, mc.fovDeg);
			}
			Arsenal::Photograph(player, !st.gtaMenuOpen);
		} else {
			// GTA animates CJ (cutscenes, vehicles, scripts, waiting for Minecraft): Steve plays it.
			Steve::SetPlayer(nullptr, 0.0f);
			Steve::Update(player, true, nullptr);
			player->bDontRender = false;
			Arsenal::Photograph(player, false);  // the view isn't Minecraft's: no photo of it
		}

		// Tell Minecraft where CJ is and where they look.
		proto::SkyState sky{};
		sky.flags = proto::kSkyInGame | (menu ? proto::kSkyMenuOpen : 0u) | (takeover || paused ? proto::kSkyLoading : 0u);
		sky.flags |= proto::kSkyCrimeHud | (st.hudOnly ? proto::kSkyHudOnly : 0u);
		sky.worldId = st.worldId;
		sky.collisionEpoch = epoch;
		sky.posX = current.x;
		sky.posY = current.y;
		sky.posZ = current.z;
		sky.yaw = st.yaw;
		sky.pitch = st.pitch;
		sky.teleportSeq = teleportSeq;
		sky.viewportW = static_cast<std::uint32_t>(st.viewportW);
		sky.viewportH = static_cast<std::uint32_t>(st.viewportH);
		sky.gameHour = float(CClock::ms_nGameClockHours) + float(CClock::ms_nGameClockMinutes) / 60.0f;
		sky.money = CWorld::Players[0].m_nDisplayMoney;  // counts up and down like GTA's own
		Saves::Update(!menu && !paused);
		Saves::Fill(sky);
		if (CWanted* wanted = FindPlayerWanted(-1)) {
			sky.wantedLevel = wanted->m_nWantedLevel;
		}
		{
			std::scoped_lock guard(skyLock);
			lastSky = sky;
			link.WriteSkyState(sky);
		}

		settleTimer -= delta;
		if (haveMc && settleTimer <= 0.0f && !paused) {
			const Vec3 centre = puppet ? Vec3{ mc.x, mc.y, mc.z } : current;
			const bool home = !Away::Active();  // GTA's world is where Minecraft's player is
			// Blocks dug out of GTA's world: its collision around them goes to Minecraft again.
			static std::vector<Clip::Cube> dugChanged;
			dugChanged.clear();
			Dig::TakeChanged(dugChanged);
			if (!dugChanged.empty() && home) {
				Collision::Get().DigChanged(dugChanged);
			}
			if (home) {
				Collision::Get().Update(centre);
			}
			Dig::Update(centre, st.mcInWorld);
			PathAvoid::Update(st.mcInWorld && home);
			Trains::Update(st.mcInWorld && st.enabled && home);
			waterTimer -= delta;
			if (waterTimer <= 0.0f && home) {
				waterTimer = 0.1f;
				SendWater(centre);
			}
		} else if (!haveMc) {
			Dig::Update(Vec3{}, false);  // Minecraft's blocks go with it
			PathAvoid::Update(false);
		}
		// Every frame, paused or not: GTA's point lights last one frame.
		const Vec3 lightsAt = puppet ? Vec3{ mc.x, mc.y, mc.z } : current;
		BlockLights::Update(haveMc && st.mcInWorld ? &lightsAt : nullptr, delta, st.dayLight);
		SkyRoof::Update(haveMc && st.mcInWorld ? &lightsAt : nullptr);
		BlockShadows::Update(haveMc && st.mcInWorld && st.enabled);
	}

	void Watchdog()
	{
		auto& link = Link::Get();
		if (!link.Valid()) {
			return;
		}
		if (FrontEndMenuManager.m_bSaveMenuActive) {
			sawSave = true;
		}
		std::scoped_lock guard(skyLock);
		if (lastUpdateQpc == 0 || !(lastSky.flags & proto::kSkyInGame) || double(Qpc() - lastUpdateQpc) / QpcPerMs() < kStallMs) {
			return;
		}
		if (!std::exchange(stalled, true)) {
			Log("GTA paused (menu or saving); Minecraft holds its player");
		}
		proto::SkyState sky = lastSky;
		sky.flags |= proto::kSkyMenuOpen | proto::kSkyLoading;
		Saves::Fill(sky);  // GTA just saved from its menu: Minecraft copies its world meanwhile
		link.WriteSkyState(sky);
	}

	void DrawDebug()
	{
		if (FrontEndMenuManager.m_bMenuActive) {
			TakeHud(false);  // the pause menu may stop Update: give the HUD setting back from here too
		}
		if (Saves::Holding() && !FrontEndMenuManager.m_bMenuActive) {
			CFont::SetOrientation(ALIGN_CENTER);
			CFont::SetColor(CRGBA(255, 255, 255, 255));
			CFont::SetBackground(false, false);
			CFont::SetScale(0.7f, 1.6f);
			CFont::SetProportional(true);
			CFont::SetDropShadowPosition(2);
			CFont::SetDropColor(CRGBA(0, 0, 0, 255));
			CFont::SetFontStyle(FONT_SUBTITLES);
			CFont::PrintString(float(RsGlobal.maximumWidth) / 2.0f, float(RsGlobal.maximumHeight) * 0.45f, "Loading the Minecraft world...");
		}
		const auto& st = St();
		if (!st.showDebug) {
			return;
		}
		CFont::SetOrientation(ALIGN_LEFT);
		CFont::SetColor(CRGBA(255, 255, 255, 255));
		CFont::SetBackground(true, false);
		CFont::SetBackgroundColor(CRGBA(0, 0, 0, 160));
		CFont::SetScale(0.38f, 0.95f);
		CFont::SetProportional(true);
		CFont::SetDropShadowPosition(1);
		CFont::SetDropColor(CRGBA(0, 0, 0, 255));
		CFont::SetFontStyle(FONT_SUBTITLES);
		char text[512];
		std::snprintf(text, sizeof(text),
			"GtaCraft: %s (F10 hides, F11 on/off)~n~"
			"MC feet %.2f %.2f %.2f %s~n~"
			"look %.1f / %.1f  camera %u (%.1f)  epoch %u  area %d",
			debugStatus, mc.x, mc.y, mc.z, (mc.flags & proto::kMcOnGround) ? "on ground" : "in air", st.yaw, st.pitch, mc.cameraMode, zoom, epoch,
			CGame::currArea);
		CFont::PrintString(25.0f, 25.0f, text);
	}

	std::string Describe()
	{
		char text[384];
		std::snprintf(text, sizeof(text),
			"\"status\":\"%s\",\"epoch\":%u,\"mc\":{\"x\":%.3f,\"y\":%.3f,\"z\":%.3f,\"yaw\":%.2f,\"pitch\":%.2f,\"onGround\":%s,\"camera\":%u}",
			debugStatus, epoch, mc.x, mc.y, mc.z, mc.yaw, mc.pitch, (mc.flags & proto::kMcOnGround) ? "true" : "false", mc.cameraMode);
		return text;
	}
}
