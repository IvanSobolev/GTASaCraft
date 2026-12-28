// Streams GTA's collision around the player to Minecraft (SkyCraft's Collision.h): triangles for
// the player's smooth collider, plus 1/8-block voxels for everything else, per 8x8x8-block region.
//
// Main thread: picks which regions need (re)sending and copies out every collision triangle, box
// and sphere of the buildings and objects touching them (GTA streams collision in and out, so it
// is only read there). Worker thread: voxelizes them and writes the collision ring.
#pragma once

#include "Common.h"

#include <condition_variable>
#include <thread>
#include <unordered_set>

namespace gtacraft
{
	class Collision
	{
	public:
		static Collision& Get();

		void Start();
		// Drops everything; Minecraft clears its store when it sees the new epoch.
		void Reset(std::uint32_t a_epoch);
		// Once per frame with the player's position in Minecraft coordinates.
		void Update(const Vec3& a_playerMc);
		// Whether the regions under a_mc were sent (so Minecraft can let go of the player).
		bool Ready(const Vec3& a_mc) const;
		// Blocks were dug (or filled back): the regions around them are sent again first.
		void DigChanged(const std::vector<std::array<int, 3>>& a_blocks);

		static constexpr int kRegionSize = 8;  // blocks per region edge (must match Java)

	private:
		struct Tri
		{
			float         v[9];  // three vertices, MC space
			std::uint32_t flags{ 0 };
		};
		struct Obb
		{
			float         c[3];
			float         axis[3][3];  // unit axes, MC space
			float         half[3];
			std::uint32_t flags{ 0 };
		};
		struct Sphere
		{
			float         c[3];
			float         r;
			std::uint32_t flags{ 0 };
		};
		struct Job
		{
			int                 rx{ 0 }, ry{ 0 }, rz{ 0 };
			std::uint32_t       epoch{ 0 };
			bool                clear{ false };
			std::vector<Tri>    tris;
			std::vector<Obb>    boxes;
			std::vector<Sphere> spheres;
		};
		struct Body
		{
			const void* colData;  // CCollisionData*
			bool        diggable{ false };  // a building: Minecraft can dig into it
			float       m[12];    // GTA matrix: right, forward, up, position
			float       lo[3], hi[3];  // world AABB, MC space
		};

		void GatherBodies(const Vec3& a_center);
		void Harvest(int a_rx, int a_ry, int a_rz);

		void WorkerLoop();
		void SendTriangles(const Job& a_job);
		// The ground's height per column of a region (plus one all round), spread into the gaps.
		struct Heights
		{
			static constexpr int N = kRegionSize + 2;
			float height[N][N];
			bool  known[N][N];
			bool  filled[N][N];  // spread in, not ground of its own
		};
		static bool GroundHeights(const Job& a_job, const std::vector<Tri>& a_tris, Heights& a_out);
		static void PromoteFloors(Job& a_job);
		template <class Add>
		static void AddLandUnderlay(const Job& a_job, const std::vector<Tri>& a_tris, Add&& a_add);
		void Voxelize(const Job& a_job);
		static void Triangulate(const Job& a_src, std::vector<Tri>& a_out);
		void Send(const std::vector<std::uint8_t>& a_payload, proto::ColType a_type);

		std::mutex              mutex_;
		std::condition_variable cv_;
		std::deque<Job>         queue_;
		std::thread             worker_;

		std::atomic<std::uint32_t>                  epoch_{ 0 };
		std::unordered_map<std::uint64_t, DWORD>    harvested_;  // region -> GetTickCount when sent
		std::vector<Body>                           bodies_;
		std::vector<std::array<int, 3>>             offsets_;
		std::vector<std::array<int, 3>>             urgent_;  // regions to send again first
	};
}
