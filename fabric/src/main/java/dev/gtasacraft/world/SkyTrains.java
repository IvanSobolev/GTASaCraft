package dev.gtasacraft.world;

import dev.gtasacraft.GTASaCraft;
import dev.gtasacraft.link.Proto;
import dev.gtasacraft.link.SkyLink;
import net.minecraft.core.BlockPos;
import net.minecraft.server.MinecraftServer;
import net.minecraft.server.level.ServerLevel;
import net.minecraft.server.level.ServerPlayer;
import net.minecraft.world.level.Level;
import net.minecraft.world.level.block.BaseRailBlock;
import net.minecraft.world.level.block.state.BlockState;
import org.jspecify.annotations.Nullable;

/**
 * The game's trains (GTA) and Minecraft's blocks. The game drives its trains on its own rails and
 * decides what happens to them (gta/src/Trains.cpp): a train running into Minecraft's blocks
 * breaks them (IN_TRAIN_BREAK), stops before what can't be broken (bedrock), and leaves its rails
 * where they were dug out. A rail placed where the game's railway was dug out tells the game
 * (EV_RAIL_PLACED); if it is the railway, the game mends it (IN_RESTORE_GROUND): the cells are no
 * longer dug, so its own rails come back, and the placed rail goes into them.
 */
public final class SkyTrains {
	private SkyTrains() {
	}

	private static final SkyLink.SkyState SKY = new SkyLink.SkyState();
	private static int breakLogs;
	private static int restoreLogs;
	/** Cells just given back to the game -> when. Breaking what filled them must not dig them out again (a reveal). */
	private static final it.unimi.dsi.fastutil.longs.Long2LongOpenHashMap MENDED = new it.unimi.dsi.fastutil.longs.Long2LongOpenHashMap();
	private static final long MENDED_MS = 10_000L;

	/** Was this cell given back to the game a moment ago? Server thread. */
	public static boolean justMended(BlockPos pos) {
		long at = MENDED.get(pos.asLong());
		return at != 0L && System.currentTimeMillis() - at < MENDED_MS;
	}

	/** A rail block was placed (BaseRailBlockMixin): the game is asked whether it mends its railway. */
	public static void railPlaced(Level level, BlockPos pos) {
		if (level.isClientSide() || level.dimension() != Level.OVERWORLD || !SkyLink.active()) {
			return;
		}
		SkyLink.pushEvent(Proto.EV_RAIL_PLACED, 0, pos.getX(), pos.getY(), pos.getZ(), 0.0F, 0);
	}

	private static @Nullable ServerLevel levelOf(MinecraftServer server, java.util.UUID playerId, BlockPos pos) {
		ServerPlayer player = server.getPlayerList().getPlayer(playerId);
		if (player == null) {
			return null;
		}
		ServerLevel level = player.level();
		return level.dimension() == Level.OVERWORLD && level.isLoaded(pos) ? level : null;
	}

	/** One of the game's trains ran into this block: it breaks, as if mined (drops and all). */
	public static void trainBreak(MinecraftServer server, java.util.UUID playerId, BlockPos pos) {
		ServerLevel level = levelOf(server, playerId, pos);
		if (level == null) {
			return;
		}
		BlockState state = level.getBlockState(pos);
		if (state.isAir() || state.getDestroySpeed(level, pos) < 0.0F) {
			return; // gone already, or bedrock (the game stops before that)
		}
		if (breakLogs++ < 10) {
			GTASaCraft.LOG.info("GTASaCraft: a train breaks {} at {}", state.getBlock(), pos);
		}
		level.destroyBlock(pos, true);
	}

	/** The game mends its railway in this cell (Proto.RESTORE_*). */
	public static void restore(MinecraftServer server, java.util.UUID playerId, BlockPos pos, int kind) {
		ServerLevel level = levelOf(server, playerId, pos);
		if (level == null || !SkyLink.readSkyState(SKY)) {
			return;
		}
		long now = System.currentTimeMillis();
		if (MENDED.size() > 4096) {
			MENDED.long2LongEntrySet().removeIf(e -> now - e.getLongValue() > MENDED_MS);
		}
		MENDED.put(pos.asLong(), now);
		boolean undug = SkyDig.markUndug(level, SKY.worldId, pos);
		BlockState state = level.getBlockState(pos);
		if (kind == Proto.RESTORE_RAIL) {
			if (BaseRailBlock.isRail(state)) {
				level.removeBlock(pos, false); // the game's own rails are there now
			}
		} else if (kind == Proto.RESTORE_CLEAR && !state.isAir() && state.getDestroySpeed(level, pos) >= 0.0F) {
			level.destroyBlock(pos, true); // filling the rails' bed: it's the game's again
		}
		if (restoreLogs++ < 200) {
			GTASaCraft.LOG.info("GTASaCraft: the game's railway mended at {} (kind {}, {})", pos, kind, undug ? "was dug" : "not dug");
		}
	}
}
