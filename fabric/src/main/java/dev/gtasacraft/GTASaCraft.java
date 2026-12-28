package dev.gtasacraft;

import dev.gtasacraft.combat.SkyCombat;
import dev.gtasacraft.link.SkyLink;
import net.fabricmc.api.ModInitializer;
import net.minecraft.world.entity.EquipmentSlot;
import net.fabricmc.fabric.api.event.lifecycle.v1.ServerLifecycleEvents;
import net.fabricmc.fabric.api.event.lifecycle.v1.ServerTickEvents;
import net.fabricmc.fabric.api.networking.v1.ServerPlayConnectionEvents;
import net.minecraft.server.MinecraftServer;
import net.minecraft.server.level.ServerPlayer;
import net.minecraft.world.item.ItemStack;
import net.minecraft.world.item.Items;
import net.minecraft.world.level.gamerules.GameRules;
import org.slf4j.Logger;
import org.slf4j.LoggerFactory;

public final class GTASaCraft implements ModInitializer {
	public static final String MOD_ID = "gtasacraft";
	public static final String WORLD_NAME = "GTASaCraft";
	public static final Logger LOG = LoggerFactory.getLogger(MOD_ID);
	private static final String START_TAG = "gtasacraft_start";

	@Override
	public void onInitialize() {
		SkyCombat.init();
		dev.gtasacraft.combat.GameThrowables.init();
		dev.gtasacraft.net.SkyNet.init();
		dev.gtasacraft.world.SkyDig.init();
		dev.gtasacraft.world.SkyPortals.init();
		ServerLifecycleEvents.SERVER_STARTED.register(GTASaCraft::configureServer);
		ServerTickEvents.END_SERVER_TICK.register(GTASaCraft::followGameClock);
		ServerPlayConnectionEvents.JOIN.register((handler, sender, server) -> {
			giveStarterKit(handler.getPlayer());
			dressTestGuest(handler.getPlayer());
		});
	}

	/**
	 * The mirror world is a void that only exists to host the player; the game drives time. Mobs
	 * spawn the vanilla way on Minecraft blocks (its void biome has the plains' mobs) and, rarely,
	 * on the game's ground at night (SkyMobSpawn).
	 */
	private static void configureServer(MinecraftServer server) {
		GameRules rules = server.getGameRules();
		rules.set(GameRules.ADVANCE_TIME, false, server);
		rules.set(GameRules.ADVANCE_WEATHER, false, server);
		rules.set(GameRules.SPAWN_MOBS, true, server);
		rules.set(GameRules.SPAWN_MONSTERS, true, server);
		rules.set(GameRules.SPAWN_PHANTOMS, false, server);
		rules.set(GameRules.SPAWN_PATROLS, false, server);
		rules.set(GameRules.SPAWN_WANDERING_TRADERS, false, server);
		rules.set(GameRules.PLAYER_MOVEMENT_CHECK, false, server);
		rules.set(GameRules.KEEP_INVENTORY, true, server);
		// A respawn looks for a safe spot around the world spawn, loading and scanning (the whole
		// tall column of) up to 441 chunks of this void for one: seconds of a frozen server after
		// every death (16 s once). Only the spawn itself: the game puts the player at its own
		// respawn point (the hospital) right after anyway.
		rules.set(GameRules.RESPAWN_RADIUS, 0, server);
		rules.set(GameRules.IMMEDIATE_RESPAWN, true, server);
		rules.set(GameRules.SHOW_ADVANCEMENT_MESSAGES, false, server);
		server.getCommands().performPrefixedCommand(server.createCommandSourceStack().withSuppressedOutput(), "time set noon");
		LOG.info("GTASaCraft: mirror world configured");
		clockTicks = -1;
	}

	private static final SkyLink.SkyState CLOCK_SKY = new SkyLink.SkyState();
	private static long clockTicks = -1;

	/**
	 * Minecraft's time of day follows the game's clock, so undead burn only in the game's daylight
	 * (beds and the hand's lighting go by it too). Day time 0 is 6:00, 6000 noon.
	 */
	private static void followGameClock(MinecraftServer server) {
		if (!SkyLink.active() || !SkyLink.readSkyState(CLOCK_SKY) || !CLOCK_SKY.inGame()) {
			return;
		}
		float hour = CLOCK_SKY.gameHour;
		if (!Float.isFinite(hour) || hour < 0.0F || hour >= 24.0F) {
			return;
		}
		long ticks = Math.floorMod((long) Math.floor((hour - 6.0F) * 1000.0F), 24000L);
		// A game minute is ~17 ticks: set once it has moved on, not every tick.
		long moved = Math.abs(ticks - clockTicks);
		if (clockTicks >= 0 && Math.min(moved, 24000L - moved) < 10) {
			return;
		}
		clockTicks = ticks;
		server.getCommands().performPrefixedCommand(server.createCommandSourceStack().withSuppressedOutput(), "time set " + ticks);
	}

	/**
	 * Local multiplayer test guests (tools/fake_guest.py; named Guest, Guest2, ...) wear a random
	 * mix of iron and diamond armour, so they're easy to tell apart.
	 */
	private static void dressTestGuest(ServerPlayer player) {
		if (!player.getName().getString().startsWith("Guest")) {
			return;
		}
		var random = player.getRandom();
		EquipmentSlot[] slots = { EquipmentSlot.HEAD, EquipmentSlot.CHEST, EquipmentSlot.LEGS, EquipmentSlot.FEET };
		net.minecraft.world.item.Item[][] pieces = {
			{ Items.IRON_HELMET, Items.DIAMOND_HELMET },
			{ Items.IRON_CHESTPLATE, Items.DIAMOND_CHESTPLATE },
			{ Items.IRON_LEGGINGS, Items.DIAMOND_LEGGINGS },
			{ Items.IRON_BOOTS, Items.DIAMOND_BOOTS },
		};
		for (int i = 0; i < slots.length; i++) {
			player.setItemSlot(slots[i], new ItemStack(pieces[i][random.nextBoolean() ? 1 : 0]));
		}
		LOG.info("GTASaCraft: dressed test guest {} in iron and diamond", player.getName().getString());
	}

	/**
	 * A new player starts with nothing but an oak sapling: enough to get going the Minecraft way
	 * (a tree, wood, tools). Weapons and armour come from the game's own pickups (GameArsenal).
	 */
	private static void giveStarterKit(ServerPlayer player) {
		if (player.entityTags().contains(START_TAG) || !player.getInventory().isEmpty()) {
			return;
		}
		player.getInventory().add(new ItemStack(Items.OAK_SAPLING));
		player.addTag(START_TAG);
		LOG.info("GTASaCraft: gave {} a sapling to start with", player.getName().getString());
	}
}
