package dev.gtasacraft.client;

import dev.gtasacraft.world.SkyCollision;
import dev.gtasacraft.world.SkyTri;
import dev.gtasacraft.world.TriCollider;
import java.util.ArrayList;
import java.util.List;
import net.minecraft.client.player.LocalPlayer;
import net.minecraft.world.entity.Entity;
import net.minecraft.world.phys.AABB;
import net.minecraft.world.phys.Vec3;

/** Feeds the local player's movement through {@link TriCollider} against nearby Skyrim triangles. */
public final class SkyCollider {
	private SkyCollider() {
	}

	public static Vec3 collide(LocalPlayer player, Vec3 move) {
		AABB box = player.getBoundingBox();
		double step = player.maxUpStep();
		List<SkyTri> tris = new ArrayList<>();
		SkyCollision.trianglesNear(box.expandTowards(move).inflate(1.0, 1.0 + step, 1.0), tris);
		if (tris.isEmpty()) {
			return move;
		}
		double[] r = TriCollider.resolve(
			tris, (box.minX + box.maxX) * 0.5, box.minY, (box.minZ + box.maxZ) * 0.5, box.getXsize() * 0.5, box.getYsize(), step, player.onGround(),
			move.x, move.y, move.z
		);
		if (r[0] == move.x && r[1] == move.y && r[2] == move.z) {
			return move;
		}
		// The triangle pass (snapping down a slope, pushing out of a wall) can move the player into a
		// Minecraft block placed on the terrain; collide that result with Minecraft blocks again.
		return Entity.collideBoundingBox(player, new Vec3(r[0], r[1], r[2]), box, player.level(), List.of());
	}

	// Stuck watch (diagnostics): the player keeps asking to move and goes nowhere.
	private static final int STUCK_TICKS = 40;
	private static final long STUCK_LOG_MS = 10_000L;
	private static int stuckTicks;
	private static long lastStuckLog;
	private static int stuckLogs;

	/**
	 * Logs what holds the player when movement it asks for keeps coming back (nearly) nothing for
	 * two seconds: what vanilla's pass (Minecraft blocks, the walls of dug holes) and the triangle
	 * pass each left of it, the boxes around, the game's surfaces around and the dug cells.
	 */
	public static void watchStuck(LocalPlayer player, Vec3 asked, Vec3 vanilla, Vec3 result) {
		boolean trying = asked.horizontalDistanceSqr() > 0.0025 || asked.y > 0.05;
		boolean went = result.horizontalDistanceSqr() > asked.horizontalDistanceSqr() * 0.04 || (asked.y > 0.05 && result.y > asked.y * 0.2);
		if (!trying || went || player.isSpectator()) {
			stuckTicks = 0;
			return;
		}
		long now = System.currentTimeMillis();
		if (++stuckTicks < STUCK_TICKS || now - lastStuckLog < STUCK_LOG_MS || stuckLogs >= 20) {
			return;
		}
		lastStuckLog = now;
		stuckLogs++;
		AABB box = player.getBoundingBox();
		var level = player.level();
		var log = dev.gtasacraft.GTASaCraft.LOG;
		log.warn("GTASaCraft: STUCK at {} {} {} (onGround {}, flying {}): asked {} -> after blocks {} -> after triangles {}", box.minX, box.minY, box.minZ,
			player.onGround(), player.getAbilities().flying, asked, vanilla, result);
		StringBuilder boxes = new StringBuilder();
		for (var shape : level.getBlockCollisions(player, box.inflate(0.6))) {
			for (AABB b : shape.toAabbs()) {
				if (boxes.length() < 1500) {
					boxes.append(String.format(" [%.2f %.2f %.2f .. %.2f %.2f %.2f]", b.minX, b.minY, b.minZ, b.maxX, b.maxY, b.maxZ));
				}
			}
		}
		log.warn("GTASaCraft: STUCK block/wall boxes around:{}", boxes);
		List<SkyTri> tris = new ArrayList<>();
		SkyCollision.trianglesNear(box.inflate(1.0, 1.5, 1.0), tris);
		StringBuilder surfaces = new StringBuilder();
		for (SkyTri t : tris) {
			if (surfaces.length() < 1500) {
				surfaces.append(String.format(" [y %.2f..%.2f x %.2f..%.2f z %.2f..%.2f%s%s]", t.minY, t.maxY, t.minX, t.maxX, t.minZ, t.maxZ,
					t.walkable ? " walk" : "", t.diggable ? " dig" : ""));
			}
		}
		log.warn("GTASaCraft: STUCK {} game surfaces around:{}", tris.size(), surfaces);
		StringBuilder dug = new StringBuilder();
		int fx = net.minecraft.util.Mth.floor(player.getX()), fy = net.minecraft.util.Mth.floor(box.minY), fz = net.minecraft.util.Mth.floor(player.getZ());
		for (int dy = -1; dy <= 2; dy++) {
			for (int dx = -1; dx <= 1; dx++) {
				for (int dz = -1; dz <= 1; dz++) {
					if (dev.gtasacraft.world.SkyDig.dugAt(level, fx + dx, fy + dy, fz + dz)) {
						dug.append(String.format(" (%d %d %d)", fx + dx, fy + dy, fz + dz));
					}
				}
			}
		}
		log.warn("GTASaCraft: STUCK dug cells around:{}", dug.length() == 0 ? " none" : dug);
	}

	/** The Skyrim ground the feet at (x, y, z) are sunk into, at most {@code maxAbove} up, or NaN. */
	public static double groundAt(double x, double y, double z, double maxAbove) {
		List<SkyTri> tris = new ArrayList<>();
		SkyCollision.trianglesNear(new AABB(x - 1, y - 4, z - 1, x + 1, y + maxAbove + 1, z + 1), tris);
		return TriCollider.groundAt(tris, x, y, z, maxAbove);
	}
}
