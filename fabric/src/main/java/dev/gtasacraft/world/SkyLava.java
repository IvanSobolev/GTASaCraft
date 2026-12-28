package dev.gtasacraft.world;

import static dev.gtasacraft.link.Proto.DIG_CAVE;
import static dev.gtasacraft.link.Proto.DIG_LAVA;
import static dev.gtasacraft.link.Proto.DIG_NONE;

/**
 * Lava under the game's ground (see SkyDig.classify): rare lakes just over the bedrock, as
 * Minecraft's lava lakes lie near the bottom of its world, and lone lava sources in the deepslate
 * that pour into a tunnel dug next to them. Where they are is fixed, not the world
 * seed: every player's client (which decides what's revealed) must agree.
 */
public final class SkyLava {
	private SkyLava() {
	}

	/** Each square of this many blocks may hold one lava lake. */
	private static final int LAKE_AREA = 24;
	/** Out of 100 squares, this many have a lake (rare: about one deep column in thirty). */
	private static final int LAKE_CHANCE = 30;
	/** Out of 1000 deepslate blocks, this many are a lone lava source: a spring that breaks into a tunnel. */
	private static final int SPRING_CHANCE = 3;
	/** How far under the land a lake's surface is: lava below, air above, bedrock right under it. */
	private static final double LAKE_SURFACE = SkyDig.BEDROCK_DEPTH - 3.5;
	private static final double LAKE_HALF_HEIGHT = 3.0;
	private static final long SALT = 0x5A4C415641L;

	/**
	 * The lava lake (if any) around a cell this deep under the land: DIG_LAVA under its surface,
	 * DIG_CAVE (its open air) over it, DIG_NONE outside every lake. Lakes are squashed ellipsoids.
	 */
	public static int lake(int x, int z, double depth) {
		if (Math.abs(depth - LAKE_SURFACE) > LAKE_HALF_HEIGHT) {
			return DIG_NONE;
		}
		int ax = Math.floorDiv(x, LAKE_AREA), az = Math.floorDiv(z, LAKE_AREA);
		long h = mix(SALT ^ mix(ax * 73856093L ^ az * 83492791L));
		if (Long.remainderUnsigned(h, 100) >= LAKE_CHANCE) {
			return DIG_NONE;
		}
		// Radii 3..6, the centre far enough inside the square that the lake stays in it.
		double rx = 3 + (int) ((h >>> 8) & 3), rz = 3 + (int) ((h >>> 10) & 3);
		int margin = 7;
		double cx = ax * LAKE_AREA + margin + (int) ((h >>> 16) % (LAKE_AREA - 2 * margin + 1)) + 0.5;
		double cz = az * LAKE_AREA + margin + (int) ((h >>> 32) % (LAKE_AREA - 2 * margin + 1)) + 0.5;
		double dx = (x + 0.5 - cx) / rx, dz = (z + 0.5 - cz) / rz, dy = (depth - LAKE_SURFACE) / LAKE_HALF_HEIGHT;
		if (dx * dx + dz * dz + dy * dy > 1.0) {
			return DIG_NONE;
		}
		return depth >= LAKE_SURFACE ? DIG_LAVA : DIG_CAVE;
	}

	/** A lone lava source in the deepslate, or not. */
	public static boolean spring(int x, int y, int z) {
		long h = mix(SALT ^ 0x5350524E47L ^ mix(x * 73856093L ^ y * 19349663L ^ z * 83492791L));
		return Long.remainderUnsigned(h, 1000) < SPRING_CHANCE;
	}

	private static long mix(long z) {
		z = (z ^ (z >>> 30)) * 0xBF58476D1CE4E5B9L;
		z = (z ^ (z >>> 27)) * 0x94D049BB133111EBL;
		return z ^ (z >>> 31);
	}
}
