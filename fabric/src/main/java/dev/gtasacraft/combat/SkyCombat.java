package dev.gtasacraft.combat;

import dev.gtasacraft.GTASaCraft;
import dev.gtasacraft.link.Proto;
import dev.gtasacraft.link.SkyLink;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.Iterator;
import java.util.List;
import java.util.Map;
import net.fabricmc.fabric.api.event.lifecycle.v1.ServerTickEvents;
import net.fabricmc.fabric.api.object.builder.v1.entity.FabricDefaultAttributeRegistry;
import net.minecraft.core.Registry;
import net.minecraft.core.registries.BuiltInRegistries;
import net.minecraft.core.registries.Registries;
import net.minecraft.network.chat.Component;
import net.minecraft.resources.Identifier;
import net.minecraft.resources.ResourceKey;
import net.minecraft.server.MinecraftServer;
import net.minecraft.server.level.ServerLevel;
import net.minecraft.server.level.ServerPlayer;
import net.minecraft.world.damagesource.DamageSource;
import net.minecraft.world.damagesource.DamageSources;
import net.minecraft.world.entity.Entity;
import net.minecraft.world.entity.EntityType;
import net.minecraft.world.entity.LivingEntity;
import net.minecraft.world.entity.MobCategory;
import org.jspecify.annotations.Nullable;

/**
 * Combat between the Minecraft player and Skyrim actors, server side.
 *
 * <p>Every Skyrim actor near the player gets an invisible {@link SkyrimActorEntity} at its exact
 * position. Minecraft weapons hit those like any mob; the resulting damage is sent to Skyrim, which
 * applies it to the real actor (scaled by level) and makes it fight back. Skyrim's hits on the player
 * come back as Minecraft damage from the attacker's stand-in, so armor, shields, knockback, hurt
 * sounds and death all work the Minecraft way.
 */
public final class SkyCombat {
	public static final ResourceKey<EntityType<?>> SKYRIM_ACTOR_KEY =
		ResourceKey.create(Registries.ENTITY_TYPE, Identifier.fromNamespaceAndPath(GTASaCraft.MOD_ID, "game_actor"));
	public static final EntityType<SkyrimActorEntity> SKYRIM_ACTOR = Registry.register(
		BuiltInRegistries.ENTITY_TYPE,
		SKYRIM_ACTOR_KEY,
		EntityType.Builder.<SkyrimActorEntity>of(SkyrimActorEntity::new, MobCategory.MISC)
			.sized(0.6F, 1.8F)
			.noSave()
			.noSummon()
			.noLootTable()
			.clientTrackingRange(10)
			.updateInterval(1)
			.build(SKYRIM_ACTOR_KEY)
	);

	/** Skyrim damage is divided by this for Minecraft (a 15-damage bandit swing = 3 = 1.5 hearts). */
	public static final float SKYRIM_TO_MC_DAMAGE = 5.0F;

	private static final Map<Integer, SkyrimActorEntity> PROXIES = new HashMap<>();
	private static final List<SkyLink.Actor> ACTORS = new ArrayList<>();

	private SkyCombat() {
	}

	public static void init() {
		FabricDefaultAttributeRegistry.register(SKYRIM_ACTOR, LivingEntity.createLivingAttributes());
		ServerTickEvents.END_SERVER_TICK.register(SkyCombat::serverTick);
	}

	public static @Nullable SkyrimActorEntity proxy(int formId) {
		return PROXIES.get(formId);
	}

	private static void serverTick(MinecraftServer server) {
		List<ServerPlayer> players = server.getPlayerList().getPlayers();
		if (!SkyLink.active() || players.isEmpty()) {
			removeAll();
			return;
		}
		ServerLevel level = players.getFirst().level();
		for (ServerPlayer player : players) {
			pickUpNearby(player);
		}
		if (SkyLink.readActors(ACTORS)) {
			sync(level);
		}
		// Hits land during the tick (melee, sweeps, arrows, fire); send one combined hit per actor.
		for (SkyrimActorEntity proxy : PROXIES.values()) {
			float[] hit = proxy.takeHit();
			if (hit != null && (hit[0] > 0.0F || hit[3] > 0.0F)) {
				int monster = Float.floatToRawIntBits(hit[6]);
				boolean byPlayer = hit[7] != 0.0F;
				if (!byPlayer) {
					// Not the player's doing, so never the player's crime: a monster's hit is blamed on
					// its stand-in (its people fight it), fire, lava or a stray blast on nobody (0).
					SkyLink.pushEvent(Proto.EV_MOB_HIT_ACTOR, proxy.formId(), hit[0], hit[1], hit[2], hit[3], Float.floatToRawIntBits(hit[4]), monster);
				} else {
					SkyLink.pushEvent(
						Proto.EV_HIT_ACTOR, proxy.formId(), hit[0], hit[1], hit[2], hit[3], Float.floatToRawIntBits(hit[4]), Float.floatToRawIntBits(hit[5])
					);
				}
				GTASaCraft.LOG.info("GTASaCraft: hit {} for {} (knockback {})", proxy.getName().getString(), hit[0], hit[3]);
			}
		}
	}

	private static void sync(ServerLevel level) {
		Map<Integer, SkyLink.Actor> live = new HashMap<>();
		for (SkyLink.Actor a : ACTORS) {
			if (!a.dead()) {
				live.put(a.formId(), a);
			}
		}
		for (Iterator<Map.Entry<Integer, SkyrimActorEntity>> it = PROXIES.entrySet().iterator(); it.hasNext(); ) {
			Map.Entry<Integer, SkyrimActorEntity> e = it.next();
			SkyrimActorEntity proxy = e.getValue();
			if (!live.containsKey(e.getKey()) || proxy.isRemoved() || proxy.level() != level) {
				proxy.discard();
				it.remove();
			}
		}
		int before = PROXIES.size();
		for (SkyLink.Actor a : live.values()) {
			SkyrimActorEntity proxy = PROXIES.get(a.formId());
			if (proxy == null) {
				proxy = new SkyrimActorEntity(SKYRIM_ACTOR, level);
				proxy.setFormId(a.formId());
				proxy.setVehicleBox(a.vehicle());
				proxy.setSize(a.width(), a.height());
				proxy.snapTo(a.x(), a.y(), a.z(), a.yaw(), 0.0F);
				if (!a.name().isEmpty()) {
					proxy.setCustomName(Component.literal(a.name()));
				}
				if (!level.addFreshEntity(proxy)) {
					continue;
				}
				PROXIES.put(a.formId(), proxy);
				continue;
			}
			proxy.setSize(a.width(), a.height());
			proxy.setPos(a.x(), a.y(), a.z());
			proxy.setYRot(a.yaw());
			proxy.setYHeadRot(a.yaw());
			stepOnTriggers(level, proxy);
		}
		if (PROXIES.size() != before && (PROXIES.size() % 5 == 0 || PROXIES.size() < 5)) {
			GTASaCraft.LOG.info("GTASaCraft: {} game actors mirrored as hittable stand-ins", PROXIES.size());
		}
	}

	/**
	 * Skyrim's NPCs press pressure plates and trip tripwires. Their stand-ins are placed, not moved
	 * (no physics), so Minecraft never checks what they step into; do it for those blocks here.
	 */
	private static void stepOnTriggers(ServerLevel level, SkyrimActorEntity proxy) {
		var box = proxy.getBoundingBox().deflate(1.0E-5);
		var from = net.minecraft.core.BlockPos.containing(box.minX, box.minY, box.minZ);
		var to = net.minecraft.core.BlockPos.containing(box.maxX, box.maxY, box.maxZ);
		for (var pos : net.minecraft.core.BlockPos.betweenClosed(from, to)) {
			var state = level.getBlockState(pos);
			if (state.getBlock() instanceof net.minecraft.world.level.block.BasePressurePlateBlock
				|| state.getBlock() instanceof net.minecraft.world.level.block.TripWireBlock) {
				state.entityInside(level, pos, proxy, net.minecraft.world.entity.InsideBlockEffectApplier.NOOP, true);
			}
		}
	}

	/**
	 * Items and stuck arrows on Skyrim ground rest on its collision voxels, which on steep or rough
	 * terrain can sit a little off from where the player (on Skyrim's exact triangles) stands.
	 * Touch them over a slightly bigger area than vanilla's so walking over them picks them up.
	 * playerTouch applies all of Minecraft's own rules (pickup delay, owner, inventory space).
	 */
	private static void pickUpNearby(ServerPlayer player) {
		if (!player.isAlive() || player.isSpectator()) {
			return;
		}
		for (Entity entity : player.level().getEntities(player, player.getBoundingBox().inflate(1.25, 1.0, 1.25))) {
			if (!entity.isRemoved() && (entity instanceof net.minecraft.world.entity.item.ItemEntity
				|| entity instanceof net.minecraft.world.entity.projectile.arrow.AbstractArrow)) {
				entity.playerTouch(player);
			}
		}
	}

	private static void removeAll() {
		if (PROXIES.isEmpty()) {
			return;
		}
		PROXIES.values().forEach(Entity::discard);
		PROXIES.clear();
	}

	/**
	 * Skyrim hit the player. Runs on the server thread. {@code kind} is a Proto.HURT_* value and
	 * {@code skyrimDamage} is what Skyrim would have taken off the player's health.
	 */
	public static void hurtPlayer(ServerPlayer player, int kind, float skyrimDamage, int attackerFormId, int flags) {
		if (!player.isAlive() || skyrimDamage <= 0.0F) {
			return;
		}
		ServerLevel level = player.level();
		SkyrimActorEntity attacker = PROXIES.get(attackerFormId);
		if (attacker != null && attacker.distanceToSqr(player) > 24.0 * 24.0) {
			attacker = null; // a guest's own NPC with the same form id as one of the host's
		}
		DamageSources sources = level.damageSources();
		// Hits and shots from the actor's stand-in (a held-up shield stops what comes from in front of
		// it); from nobody known still hits armour, which wears down as Minecraft's does.
		DamageSource source = switch (kind) {
			case Proto.HURT_MELEE -> attacker != null ? sources.mobAttack(attacker) : gameSource(level, STRUCK);
			case Proto.HURT_PROJECTILE -> attacker != null ? sources.mobProjectile(attacker, attacker) : gameSource(level, GUNSHOT);
			case Proto.HURT_MAGIC -> attacker != null ? sources.indirectMagic(attacker, attacker) : sources.magic();
			case Proto.HURT_EXPLOSION -> sources.explosion(attacker, attacker);
			default -> sources.generic();
		};
		float damage = skyrimDamage / SKYRIM_TO_MC_DAMAGE;
		float healthBefore = player.getHealth();
		boolean blocking = player.isBlocking();
		boolean hurt = player.hurtServer(level, source, damage);
		trainDefence(player, damage, blocking && player.getHealth() >= healthBefore - 1.0E-3F);
		GTASaCraft.LOG.info("GTASaCraft: the game hit the player for {} ({} Minecraft): health {} -> {}{}", skyrimDamage, damage, healthBefore, player.getHealth(),
			hurt ? "" : " (blocked/immune)");
		if (hurt && attacker != null && (flags & Proto.HURT_POWER_ATTACK) != 0 && !player.isBlocking()) {
			// Power attacks shove harder, like a sprint hit does in Minecraft.
			player.knockback(0.5, attacker.getX() - player.getX(), attacker.getZ() - player.getZ(), source, damage);
		}
	}

	/** The game's own hits from nobody Minecraft knows (data/gtasacraft/damage_type): armour takes them. */
	private static final ResourceKey<net.minecraft.world.damagesource.DamageType> GUNSHOT =
		ResourceKey.create(Registries.DAMAGE_TYPE, Identifier.fromNamespaceAndPath(GTASaCraft.MOD_ID, "gunshot"));
	private static final ResourceKey<net.minecraft.world.damagesource.DamageType> STRUCK =
		ResourceKey.create(Registries.DAMAGE_TYPE, Identifier.fromNamespaceAndPath(GTASaCraft.MOD_ID, "struck"));

	private static DamageSource gameSource(ServerLevel level, ResourceKey<net.minecraft.world.damagesource.DamageType> type) {
		return new DamageSource(level.registryAccess().lookupOrThrow(Registries.DAMAGE_TYPE).getOrThrow(type));
	}

	/**
	 * Skyrim skills for taking a hit: Block when the shield caught it, otherwise Light or Heavy
	 * Armor by what the player mostly wears (leather, chainmail, gold, copper and turtle count as
	 * light; iron, diamond and netherite as heavy). Only the host's own Skyrim is told.
	 */
	private static void trainDefence(ServerPlayer player, float damage, boolean blocked) {
		if (!dev.gtasacraft.net.SkyNet.isHost(player) || damage <= 0.0F) {
			return;
		}
		if (blocked) {
			SkyLink.pushEvent(Proto.EV_SKILL_USE, Proto.SKILL_BLOCK, damage, 0.0F, 0.0F, 0.0F, 0);
			return;
		}
		int light = 0, heavy = 0;
		for (var slot : new net.minecraft.world.entity.EquipmentSlot[] { net.minecraft.world.entity.EquipmentSlot.HEAD, net.minecraft.world.entity.EquipmentSlot.CHEST,
			net.minecraft.world.entity.EquipmentSlot.LEGS, net.minecraft.world.entity.EquipmentSlot.FEET }) {
			var stack = player.getItemBySlot(slot);
			if (stack.isEmpty()) {
				continue;
			}
			String path = net.minecraft.core.registries.BuiltInRegistries.ITEM.getKey(stack.getItem()).getPath();
			if (path.startsWith("iron_") || path.startsWith("diamond_") || path.startsWith("netherite_")) {
				heavy++;
			} else {
				light++;
			}
		}
		if (light + heavy > 0) {
			SkyLink.pushEvent(Proto.EV_SKILL_USE, heavy > light ? Proto.SKILL_HEAVY_ARMOR : Proto.SKILL_LIGHT_ARMOR, damage * (light + heavy) / 4.0F, 0.0F, 0.0F,
				0.0F, 0);
		}
	}

	/**
	 * The game hurt a Minecraft monster (its people fighting it): Minecraft damage from the
	 * attacking actor's stand-in when there is one, so the monster fights back at that actor.
	 */
	public static void hurtMob(MinecraftServer server, java.util.UUID playerId, int entityId, float gameDamage, int attackerFormId) {
		ServerPlayer player = server.getPlayerList().getPlayer(playerId);
		if (player == null) {
			return;
		}
		ServerLevel level = player.level();
		if (!(level.getEntity(entityId) instanceof LivingEntity mob) || !mob.isAlive() || mob instanceof SkyrimActorEntity) {
			return;
		}
		SkyrimActorEntity attacker = PROXIES.get(attackerFormId);
		DamageSources sources = level.damageSources();
		DamageSource source = attackerFormId == -1 ? sources.playerAttack(player) // CJ's car: the player's doing
			: attacker != null && !attacker.isVehicleBox() ? sources.mobAttack(attacker) : sources.generic();
		boolean hurt = mob.hurtServer(level, source, gameDamage / SKYRIM_TO_MC_DAMAGE);
		if (loggedMobHurts < 10) {
			loggedMobHurts++;
			GTASaCraft.LOG.info("GTASaCraft: the game hurt {} for {} by {}{}", mob.getName().getString(), gameDamage / SKYRIM_TO_MC_DAMAGE,
				attackerFormId == -1 ? "the player" : attacker != null ? "actor " + Integer.toHexString(attackerFormId) : "nobody known (actor " + Integer.toHexString(attackerFormId) + ")",
				hurt ? "" : " (no effect)");
		}
	}

	private static int loggedMobHurts;

	/** The game shoved something (a car hit it): the player when {@code entityId} is 0, else that entity. */
	public static void push(MinecraftServer server, java.util.UUID playerId, int entityId, double x, double y, double z) {
		ServerPlayer player = server.getPlayerList().getPlayer(playerId);
		if (player == null) {
			return;
		}
		Entity target = entityId == 0 ? player : player.level().getEntity(entityId);
		if (target == null || target instanceof SkyrimActorEntity || !target.isAlive()) {
			return;
		}
		target.push(x, y, z);
		target.needsSync = true; // a player's client takes the new motion from the server
	}

	/**
	 * The game set something alight (the player when {@code entityId} is 0): Minecraft's own
	 * burning follows (fire ticks, its damage, water putting it out, fire resistance). Standing in
	 * the game's fire also takes Minecraft's in-fire damage, as a fire block would deal.
	 */
	public static void ignite(MinecraftServer server, java.util.UUID playerId, int entityId, int ticks, boolean inFire) {
		ServerPlayer player = server.getPlayerList().getPlayer(playerId);
		if (player == null) {
			return;
		}
		ServerLevel level = player.level();
		Entity target = entityId == 0 ? player : level.getEntity(entityId);
		if (target == null || target instanceof SkyrimActorEntity || !target.isAlive() || target.fireImmune()) {
			return;
		}
		if (target.getRemainingFireTicks() < ticks) {
			target.igniteForTicks(ticks);
		}
		if (inFire) {
			target.hurtServer(level, level.damageSources().inFire(), 1.0F);
		}
	}

	/** The explosion going off right now is the game's own (gameExplosion): it isn't sent back to the game. */
	public static boolean gameBlast;

	/**
	 * The game's explosions (GTA's cars, rockets, grenades...) as Minecraft explosions of the same
	 * power: they break blocks and dig the game's ground exactly like TNT (SkyDigBlast), and throw
	 * things about. Nobody living is hurt by it: the game's own blast already hurt the player, its
	 * people and the monsters' stand-ins, and that damage reaches Minecraft by its own way.
	 */
	public static void gameExplosion(MinecraftServer server, java.util.UUID playerId, double x, double y, double z, float power) {
		ServerPlayer player = server.getPlayerList().getPlayer(playerId);
		if (player == null || power <= 0.0F) {
			return;
		}
		ServerLevel level = player.level();
		if (!level.isLoaded(net.minecraft.core.BlockPos.containing(x, y, z))) {
			return;
		}
		gameBlast = true;
		try {
			level.explode(null, null, GAME_BLAST, x, y, z, power, false, net.minecraft.world.level.Level.ExplosionInteraction.TNT);
		} finally {
			gameBlast = false;
		}
	}

	private static final net.minecraft.world.level.ExplosionDamageCalculator GAME_BLAST = new net.minecraft.world.level.ExplosionDamageCalculator() {
		@Override
		public boolean shouldDamageEntity(net.minecraft.world.level.Explosion explosion, Entity entity) {
			return !(entity instanceof LivingEntity) && super.shouldDamageEntity(explosion, entity);
		}
	};

	/** Form id of the Skyrim actor behind a damage source, or 0. */
	public static int attackerFormId(DamageSource source) {
		return source.getEntity() instanceof SkyrimActorEntity proxy ? proxy.formId() : 0;
	}
}
