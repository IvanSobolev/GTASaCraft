package dev.gtasacraft.world;

import net.minecraft.core.BlockPos;

/**
 * The game's geometry as Minecraft's pathfinder sees it. Its blocks are all air to the pathfinder,
 * which reads block states rather than collision; these say which cells mobs can't stand in and
 * which ones they stand on, so vanilla's own node evaluator and navigation (PathfindingContextMixin, WalkNodeEvaluatorMixin, GroundPathNavigationMixin, PathNavigationMixin) plan
 * walks over the game's ground and around its walls. Movement itself already collides with it.
 */
public final class SkyPath {
	private SkyPath() {
	}

	/** Game geometry reaches into the upper half of this cell or fills a good part of it: nothing stands in it. */
	public static boolean blocked(BlockPos pos) {
		return SkyCollision.hasGeometry(pos) && (SkyCollision.groundTop(pos) > 0.5F || SkyCollision.solidFraction(pos) >= 0.25F);
	}

	/** The game's geometry is somewhere over this cell (a roof, a ceiling, a bridge): it's in the shade. */
	public static boolean roofed(BlockPos pos) {
		if (!SkyCollision.active()) {
			return false;
		}
		BlockPos.MutableBlockPos m = pos.mutable();
		for (int i = 1; i <= 48; i++) {
			if (SkyCollision.hasGeometry(m.move(net.minecraft.core.Direction.UP))) {
				return true;
			}
		}
		return false;
	}

	/** A mob can stand in this cell: it's free, and the game's ground under it holds it up. */
	public static boolean supported(BlockPos pos) {
		return SkyCollision.active() && !blocked(pos) && SkyCollision.supportsFromBelow(pos);
	}

	/** The height of the game's ground a mob in this cell stands on, or NaN if there is none. */
	public static double floor(BlockPos pos) {
		if (!SkyCollision.active()) {
			return Double.NaN;
		}
		if (SkyCollision.hasGeometry(pos) && !blocked(pos)) {
			return pos.getY() + SkyCollision.groundTop(pos);
		}
		BlockPos below = pos.below();
		if (SkyCollision.hasGeometry(below)) {
			return below.getY() + SkyCollision.groundTop(below);
		}
		return Double.NaN;
	}

	/**
	 * Where a path to {@code pos} should end when it's in the game's air or inside its geometry: the
	 * free cell on the ground below (or above), as vanilla does for blocks. Null when this column's
	 * ground is real Minecraft blocks (vanilla handles it) or there is none of the game's near.
	 */
	public static BlockPos surface(net.minecraft.world.level.chunk.LevelChunk chunk, BlockPos pos) {
		if (!SkyCollision.active() || !chunk.getBlockState(pos).isAir()) {
			return null;
		}
		BlockPos.MutableBlockPos m = pos.mutable();
		if (blocked(m)) {
			for (int i = 0; i < 16 && blocked(m) && chunk.getBlockState(m).isAir(); i++) {
				m.move(net.minecraft.core.Direction.UP);
			}
			return m.immutable();
		}
		for (int i = 0; i < 32; i++) {
			if (!chunk.getBlockState(m).isAir()) {
				return null; // real blocks first
			}
			if (blocked(m)) {
				return m.above();
			}
			if (SkyCollision.supportsFromBelow(m)) {
				return m.immutable();
			}
			m.move(net.minecraft.core.Direction.DOWN);
		}
		return null;
	}
}
