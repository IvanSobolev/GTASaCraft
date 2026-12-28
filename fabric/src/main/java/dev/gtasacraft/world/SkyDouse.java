package dev.gtasacraft.world;

import dev.gtasacraft.link.Proto;
import dev.gtasacraft.link.SkyLink;
import it.unimi.dsi.fastutil.longs.LongOpenHashSet;
import net.minecraft.core.BlockPos;
import net.minecraft.world.level.Level;
import net.minecraft.world.level.LevelAccessor;

/**
 * Minecraft water on the game's own fires: wherever water is poured (a bucket) or flows, the game
 * is told (EV_DOUSE) and puts its fires out there the way its own extinguisher does. Minecraft's
 * fire blocks and burning entities are Minecraft's business (vanilla water already puts them out).
 * Only the host's own game is told, as with explosions.
 */
public final class SkyDouse {
	private SkyDouse() {
	}

	/** Flowing water spreads a lot: each 2x2x2 cell is reported once a second, at most this many. */
	private static final int MAX_PER_SECOND = 32;
	private static final LongOpenHashSet SENT = new LongOpenHashSet();
	private static long second;

	/** Water reached this block (server thread). */
	public static synchronized void at(LevelAccessor level, BlockPos pos, float radius) {
		if (!(level instanceof Level l) || l.isClientSide() || l.dimension() != Level.OVERWORLD || !SkyCollision.active()) {
			return;
		}
		long now = System.currentTimeMillis() / 1000L;
		if (now != second) {
			second = now;
			SENT.clear();
		}
		if (SENT.size() >= MAX_PER_SECOND || !SENT.add(BlockPos.asLong(pos.getX() >> 1, pos.getY() >> 1, pos.getZ() >> 1))) {
			return;
		}
		SkyLink.pushEvent(Proto.EV_DOUSE, 0, pos.getX() + 0.5F, pos.getY() + 0.5F, pos.getZ() + 0.5F, radius, 0);
	}
}
