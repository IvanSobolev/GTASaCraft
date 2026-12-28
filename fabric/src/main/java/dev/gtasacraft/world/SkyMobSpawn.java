package dev.gtasacraft.world;

import net.minecraft.core.BlockPos;
import net.minecraft.server.level.ServerLevel;
import net.minecraft.server.level.ServerPlayer;
import net.minecraft.world.entity.MobCategory;
import net.minecraft.world.entity.monster.Monster;
import net.minecraft.world.level.chunk.LevelChunk;
import net.minecraft.world.phys.AABB;
import org.jspecify.annotations.Nullable;

/**
 * Monsters on the game's ground at night. Vanilla's natural spawner runs unchanged: on Minecraft
 * blocks it spawns as it always does (so farms work), but the game's ground is air to it, so it
 * never spawns there. Once in a while (NaturalSpawnerMixin) one of its monster attempts is pointed
 * at a cell standing on the game's ground instead, and for that attempt only the ground under it
 * counts as a block to stand on (SpawnRulesMixin). Light, distance, mob choice and caps stay vanilla's.
 */
public final class SkyMobSpawn {
	/**
	 * Ticks between attempts on the game's ground (vanilla tries every chunk every tick). With
	 * vanilla's light checks failing about half of them at midnight, that's a monster or two a minute.
	 */
	private static final int MIN_INTERVAL = 600;
	private static final int MAX_INTERVAL = 1200;
	/** No attempt while this many monsters are already near the player. */
	private static final int NEARBY_CAP = 4;
	private static final double NEARBY_RADIUS = 48.0;
	/** Monsters per attempt (vanilla packs are up to 4). */
	private static final int PACK = 2;
	/** How far above and below the player the column is searched for the game's ground. */
	private static final int SEARCH_UP = 16;
	private static final int SEARCH_DOWN = 24;

	private static int nextTick;
	private static @Nullable MobCategory category;
	private static boolean attempting;
	private static int spawned;

	private SkyMobSpawn() {
	}

	/** Blocks under a chunk's lowest blocks that vanilla's spawn heights still reach (bedrock to sea level-ish). */
	private static final int FLOOR_DEPTH = 64;

	/** The lowest height vanilla's spawn attempts in this chunk pick from: 64 under its lowest non-empty section. */
	public static int searchFloor(LevelChunk chunk, int minY) {
		var sections = chunk.getSections();
		for (int i = 0; i < sections.length; i++) {
			if (!sections[i].hasOnlyAir()) {
				return Math.max(minY, chunk.getSectionYFromSectionIndex(i) * 16 - FLOOR_DEPTH);
			}
		}
		return minY;
	}

	/** Called at the start of each of vanilla's per-chunk attempts. */
	public static void beginAttempt(MobCategory cat) {
		category = cat;
		attempting = false;
		spawned = 0;
	}

	public static void endAttempt() {
		category = null;
		attempting = false;
	}

	/** This attempt is on the game's ground: its cells count as standing on something. */
	public static boolean attempting() {
		return attempting;
	}

	/** Whether this attempt's pack is full. */
	public static boolean packFull() {
		return attempting && spawned >= PACK;
	}

	public static void spawned(net.minecraft.world.entity.Entity mob) {
		if (attempting) {
			spawned++;
			dev.gtasacraft.GTASaCraft.LOG.info("GTASaCraft: {} spawned on the game's ground at {}", mob.getType().getDescription().getString(), mob.blockPosition().toShortString());
		}
	}

	/**
	 * Replaces vanilla's random spawn position in this chunk with one on the game's ground, when it's
	 * time for one. Null: leave vanilla's (which in the game's world is the void floor and fails).
	 */
	public static @Nullable BlockPos pick(ServerLevel level, LevelChunk chunk) {
		if (category != MobCategory.MONSTER || level.dimension() != net.minecraft.world.level.Level.OVERWORLD || !SkyCollision.active() || !level.isDarkOutside()) {
			return null;
		}
		int tick = level.getServer().getTickCount();
		if (tick < nextTick) {
			return null;
		}
		var random = level.getRandom();
		int x = chunk.getPos().getMinBlockX() + random.nextInt(16);
		int z = chunk.getPos().getMinBlockZ() + random.nextInt(16);
		ServerPlayer player = nearest(level, x + 0.5, z + 0.5);
		if (player == null || player.distanceToSqr(x + 0.5, player.getY(), z + 0.5) < 26.0 * 26.0) {
			return null; // vanilla keeps 24 blocks from players
		}

		// A random free cell standing on the game's ground in this column, around the player's height.
		// The game only describes its ground near the player, so most chunks have none: the next one
		// that does gets the attempt.
		int top = player.getBlockY() + SEARCH_UP;
		BlockPos.MutableBlockPos m = new BlockPos.MutableBlockPos(x, top, z);
		BlockPos found = null;
		int seen = 0;
		for (int y = top; y >= player.getBlockY() - SEARCH_DOWN && y > level.getMinY() + 1; y--) {
			m.setY(y);
			if (standsOnGame(chunk, m) && random.nextInt(++seen) == 0) {
				found = m.immutable();
			}
		}
		if (found == null) {
			return null;
		}
		nextTick = tick + MIN_INTERVAL + random.nextInt(MAX_INTERVAL - MIN_INTERVAL + 1);
		AABB near = player.getBoundingBox().inflate(NEARBY_RADIUS);
		if (level.getEntitiesOfClass(Monster.class, near, mob -> true).size() >= NEARBY_CAP) {
			return null;
		}
		attempting = true;
		return found;
	}

	/** A mob fits in this cell and the next one up, and the game's ground (not a block) holds it up. */
	public static boolean standsOnGame(net.minecraft.world.level.BlockGetter level, BlockPos pos) {
		return SkyCollision.isKnown(pos.getX(), pos.getY(), pos.getZ())
			&& level.getBlockState(pos).isAir() && level.getBlockState(pos.above()).isAir() && level.getBlockState(pos.below()).isAir()
			&& SkyPath.supported(pos) && !SkyPath.blocked(pos.above());
	}

	private static @Nullable ServerPlayer nearest(ServerLevel level, double x, double z) {
		ServerPlayer best = null;
		double bestSq = 128.0 * 128.0;
		for (ServerPlayer p : level.players()) {
			double dx = p.getX() - x, dz = p.getZ() - z;
			double sq = dx * dx + dz * dz;
			if (!p.isSpectator() && sq < bestSq) {
				best = p;
				bestSq = sq;
			}
		}
		return best;
	}
}
