package dev.gtasacraft.world;

import dev.gtasacraft.GTASaCraft;
import dev.gtasacraft.link.Proto;
import dev.gtasacraft.link.SkyLink;
import java.util.Optional;
import java.util.UUID;
import java.util.concurrent.ConcurrentHashMap;
import net.fabricmc.fabric.api.attachment.v1.AttachmentRegistry;
import net.fabricmc.fabric.api.attachment.v1.AttachmentType;
import net.fabricmc.fabric.api.entity.event.v1.ServerPlayerEvents;
import net.fabricmc.fabric.api.event.lifecycle.v1.ServerTickEvents;
import net.minecraft.core.BlockPos;
import net.minecraft.core.Direction;
import net.minecraft.resources.Identifier;
import net.minecraft.server.MinecraftServer;
import net.minecraft.server.level.ServerLevel;
import net.minecraft.server.level.ServerPlayer;
import net.minecraft.util.BlockUtil;
import net.minecraft.world.level.Level;
import net.minecraft.world.level.block.Blocks;
import net.minecraft.world.level.block.EndPortalFrameBlock;
import net.minecraft.world.level.block.NetherPortalBlock;
import net.minecraft.world.level.block.Portal;
import net.minecraft.world.level.block.state.BlockState;
import net.minecraft.world.level.portal.TeleportTransition;
import net.minecraft.world.phys.Vec3;
import org.jspecify.annotations.Nullable;

/**
 * Portals between the game's world (the mirror, Minecraft's overworld) and Minecraft's own Nether
 * and End. Vanilla does the travelling and the linking; this only puts things on the game's ground,
 * which Minecraft can't see far from the player:
 * <ul>
 * <li>a nether portal's exit into the game's world stands on the game's ground there (asked of the
 * game: EV_GROUND_QUERY, answered by IN_GROUND), not on vanilla's obsidian platform in the void;</li>
 * <li>the End's portal is at Area 69: a ring of empty end portal frames on the ground there, which
 * eyes of ender fly to; leaving the End brings the player back to it;</li>
 * <li>the game's player in a vehicle is driven by the game, not Minecraft, so Minecraft's portal
 * logic never sees it: the game reports a vehicle in a portal (IN_ENTER_PORTAL) and the player goes
 * through as if it had walked in.</li>
 * </ul>
 */
public final class SkyPortals {
	private SkyPortals() {
	}

	/** Where the End's portal goes: Area 69's desert, outside its west gate (MC block x/z). */
	public static final int END_SITE_X = 60, END_SITE_Z = -1890;
	/** How near a player must be before the game is asked for the ground there. */
	private static final double END_SITE_REACH = 160.0;

	/** The End portal's frame ring, once built (its centre, at the frames' height). */
	public static final AttachmentType<BlockPos> END_SITE = AttachmentRegistry.<BlockPos>builder()
		.persistent(BlockPos.CODEC)
		.buildAndRegister(Identifier.fromNamespaceAndPath(GTASaCraft.MOD_ID, "end_site"));

	// The game's ground by block column (MC y * 100, or NO_GROUND), as it answered.
	private static final ConcurrentHashMap<Long, Integer> GROUND = new ConcurrentHashMap<>();
	// Columns asked about, and when (ms): asked again if no answer comes.
	private static final ConcurrentHashMap<Long, Long> ASKED = new ConcurrentHashMap<>();
	private static final long ASK_AGAIN_MS = 3000;
	/** The game's map spans this far from its centre (GTA: 3000 metres). */
	private static final int MAP_EDGE = 3000;

	public static void init() {
		ServerTickEvents.END_SERVER_TICK.register(SkyPortals::tick);
		// Leaving the End the first time shows the credits, then Minecraft respawns the player at its
		// spawn: back to the portal at Area 69 instead.
		ServerPlayerEvents.AFTER_RESPAWN.register((oldPlayer, newPlayer, alive) -> {
			if (alive && oldPlayer.level().dimension() == Level.END) {
				TeleportTransition back = backFromEnd(newPlayer.level().getServer(), newPlayer);
				if (back != null) {
					newPlayer.teleport(back);
				}
			}
		});
	}

	private static long column(int x, int z) {
		return ((long) x << 32) | (z & 0xFFFFFFFFL);
	}

	/** The game's answer about a column (IN_GROUND). Any thread. */
	public static void onGround(int x, int z, int top) {
		GROUND.put(column(x, z), top);
		ASKED.remove(column(x, z));
		GTASaCraft.LOG.info("GTASaCraft: the game's ground at {} {}: {}", x, z, top == Proto.NO_GROUND ? "none" : String.format("%.2f", top / 100.0));
	}

	/**
	 * The top of the game's ground in a column, NaN if not known yet (and the game is asked), or
	 * -infinity if the game has none there.
	 */
	public static double groundAt(int x, int z) {
		if (Math.abs(x) > MAP_EDGE || Math.abs(z) > MAP_EDGE) {
			return Double.NEGATIVE_INFINITY; // off the game's map: vanilla's portal
		}
		Integer top = GROUND.get(column(x, z));
		if (top != null) {
			return top == Proto.NO_GROUND ? Double.NEGATIVE_INFINITY : top / 100.0;
		}
		long now = System.currentTimeMillis();
		Long asked = ASKED.get(column(x, z));
		if (asked == null || now - asked > ASK_AGAIN_MS) {
			ASKED.put(column(x, z), now);
			SkyLink.pushEvent(Proto.EV_GROUND_QUERY, 0, x, z, 0.0F, 0.0F, 0);
		}
		return Double.NaN;
	}

	// ---- nether portals out into the game's world --------------------------------------------

	/**
	 * A nether portal for the player coming out into the game's world near pos, standing on the game's
	 * ground. Empty while the game hasn't said where its ground is (the player stays in the portal and
	 * vanilla tries again). Null: vanilla's own (not the game's world, or no game ground there).
	 */
	public static @Nullable Optional<BlockUtil.FoundRectangle> createOnGround(ServerLevel level, BlockPos pos, Direction.Axis axis) {
		if (level.dimension() != Level.OVERWORLD || !SkyLink.active()) {
			return null;
		}
		double ground = groundAt(pos.getX(), pos.getZ());
		if (Double.isNaN(ground)) {
			return Optional.empty();
		}
		if (Double.isInfinite(ground)) {
			return null;
		}
		// The bottom of the frame in the cell the ground's top is in: it sits on the ground.
		BlockPos base = new BlockPos(pos.getX(), (int) Math.floor(ground), pos.getZ());
		Direction along = Direction.get(Direction.AxisDirection.POSITIVE, axis);
		BlockState portal = Blocks.NETHER_PORTAL.defaultBlockState().setValue(NetherPortalBlock.AXIS, axis);
		for (int w = -1; w <= 2; w++) {
			for (int h = -1; h <= 3; h++) {
				BlockPos p = base.relative(along, w).above(h + 1);
				boolean frame = w == -1 || w == 2 || h == -1 || h == 3;
				level.setBlock(p, frame ? Blocks.OBSIDIAN.defaultBlockState() : portal, frame ? 3 : 2 | 16);
			}
		}
		GTASaCraft.LOG.info("GTASaCraft: nether portal out into the game's world built on its ground at {}", base.toShortString());
		return Optional.of(new BlockUtil.FoundRectangle(base.above(1), 2, 3));
	}

	// ---- the End's portal at Area 69 ----------------------------------------------------------

	private static void tick(MinecraftServer server) {
		if (server.getTickCount() % 20 != 0 || !SkyLink.active()) {
			return;
		}
		ServerLevel overworld = server.overworld();
		if (overworld.getAttached(END_SITE) != null) {
			return;
		}
		boolean near = false;
		for (ServerPlayer p : overworld.players()) {
			double dx = p.getX() - END_SITE_X, dz = p.getZ() - END_SITE_Z;
			near |= dx * dx + dz * dz < END_SITE_REACH * END_SITE_REACH;
		}
		if (!near) {
			return;
		}
		double ground = groundAt(END_SITE_X, END_SITE_Z);
		if (Double.isNaN(ground) || !overworld.isLoaded(new BlockPos(END_SITE_X, 0, END_SITE_Z))) {
			return;
		}
		int y = Double.isInfinite(ground) ? 20 : (int) Math.floor(ground);
		buildEndPortal(overworld, new BlockPos(END_SITE_X, y, END_SITE_Z));
	}

	/** Twelve empty frames around a 3x3 hole, facing in, as in a stronghold's portal room. */
	private static void buildEndPortal(ServerLevel level, BlockPos centre) {
		for (int dx = -2; dx <= 2; dx++) {
			for (int dz = -2; dz <= 2; dz++) {
				boolean corner = Math.abs(dx) == 2 && Math.abs(dz) == 2;
				boolean edge = Math.abs(dx) == 2 || Math.abs(dz) == 2;
				if (!edge || corner) {
					continue;
				}
				Direction facing = dz == -2 ? Direction.SOUTH : dz == 2 ? Direction.NORTH : dx == -2 ? Direction.EAST : Direction.WEST;
				level.setBlock(centre.offset(dx, 0, dz),
					Blocks.END_PORTAL_FRAME.defaultBlockState().setValue(EndPortalFrameBlock.FACING, facing).setValue(EndPortalFrameBlock.HAS_EYE, false), 3);
			}
		}
		level.setAttached(END_SITE, centre.immutable());
		GTASaCraft.LOG.info("GTASaCraft: the End's portal frames are at Area 69, {}", centre.toShortString());
	}

	/** Where an eye of ender flies in the game's world: the End's portal (built or not). */
	public static BlockPos eyeTarget(ServerLevel level, BlockPos from) {
		BlockPos site = level.getAttached(END_SITE);
		return site != null ? site : new BlockPos(END_SITE_X, from.getY(), END_SITE_Z);
	}

	/** Out of the End: back to the frames at Area 69, beside them. Null if they were never built. */
	public static @Nullable TeleportTransition backFromEnd(MinecraftServer server, ServerPlayer player) {
		ServerLevel overworld = server.overworld();
		BlockPos site = overworld.getAttached(END_SITE);
		if (site == null) {
			return null;
		}
		Vec3 at = new Vec3(site.getX() + 0.5, site.getY() + 1.0, site.getZ() + 4.5);
		return new TeleportTransition(overworld, at, Vec3.ZERO, 180.0F, 0.0F, TeleportTransition.PLAY_PORTAL_SOUND.then(TeleportTransition.PLACE_PORTAL_TICKET));
	}

	// ---- the game's vehicles ------------------------------------------------------------------

	private static long lastVehiclePortal;

	/**
	 * The game drove its player (in a vehicle) into this portal block: ours goes through it, from
	 * there. Server thread.
	 */
	public static void enterWithVehicle(MinecraftServer server, UUID uuid, BlockPos pos, int kind) {
		ServerPlayer player = server.getPlayerList().getPlayer(uuid);
		long now = System.currentTimeMillis();
		if (player == null || now - lastVehiclePortal < 1000 || player.isOnPortalCooldown()) {
			return;
		}
		ServerLevel level = player.level();
		BlockState state = level.getBlockState(pos);
		boolean matches = kind == Proto.HAZARD_NETHER_PORTAL ? state.is(Blocks.NETHER_PORTAL) : kind == Proto.HAZARD_END_PORTAL && state.is(Blocks.END_PORTAL);
		if (!matches || !(state.getBlock() instanceof Portal portal)) {
			return;
		}
		lastVehiclePortal = now;
		player.teleportTo(pos.getX() + 0.5, pos.getY(), pos.getZ() + 0.5);
		TeleportTransition to = portal.getPortalDestination(level, player, pos);
		if (to == null) {
			return; // the exit's ground isn't known yet: the game sends the vehicle again
		}
		GTASaCraft.LOG.info("GTASaCraft: the game's vehicle took the {} at {}", kind == Proto.HAZARD_NETHER_PORTAL ? "nether portal" : "end portal", pos.toShortString());
		player.setPortalCooldown();
		player.teleport(to);
	}
}
