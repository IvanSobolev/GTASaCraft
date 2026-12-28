package dev.gtasacraft.combat;

import dev.gtasacraft.GTASaCraft;
import dev.gtasacraft.link.Proto;
import it.unimi.dsi.fastutil.ints.IntList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import net.minecraft.core.component.DataComponents;
import net.minecraft.core.registries.Registries;
import net.minecraft.nbt.CompoundTag;
import net.minecraft.network.chat.Component;
import net.minecraft.resources.ResourceKey;
import net.minecraft.server.level.ServerPlayer;
import net.minecraft.world.entity.EquipmentSlot;
import net.minecraft.world.entity.player.Player;
import net.minecraft.world.item.Item;
import net.minecraft.world.item.ItemStack;
import net.minecraft.world.item.Items;
import net.minecraft.world.item.alchemy.PotionContents;
import net.minecraft.world.item.alchemy.Potions;
import net.minecraft.world.item.component.CustomData;
import net.minecraft.world.item.component.FireworkExplosion;
import net.minecraft.world.item.component.Fireworks;
import net.minecraft.world.item.enchantment.Enchantment;
import net.minecraft.world.item.enchantment.Enchantments;
import org.jspecify.annotations.Nullable;

/**
 * The game's weapons in Minecraft's terms (GTA: gtacraft::Arsenal). The player starts with nothing
 * and gets Minecraft's counterpart of whatever the game's player picks up: the weapon once (while
 * the player has none) and its rounds as ammo every time, so a pistol is a bow and arrows, a shotgun
 * a Multishot crossbow, a rocket launcher a bow that shoots fireballs. Body armour is an iron
 * chestplate, as worn as the armour was low. Everything else is Minecraft's own: the bow's draw,
 * arrows, durability, enchantments.
 */
public final class GameArsenal {
	/** CUSTOM_DATA key naming the kit a weapon came from (the rocket launcher's fireballs go by it). */
	public static final String TAG = "gtasacraft_game_weapon";
	public static final String ROCKET_LAUNCHER = "rocket_launcher";
	public static final String HEAT_SEEKER = "heat_seeker";
	/** Grove Street green: held down with "use", the game's player sprays (tags, GTA's own). */
	public static final String SPRAY_CAN = "spray_can";
	/** CUSTOM_DATA flag: this weapon's Infinity is the game's unlimited rounds (taken off with them). */
	private static final String UNLIMITED = "gtasacraft_unlimited";
	/** GTA's eWeaponType of body armour; a = armour points (100 = a full vest). */
	public static final int ARMOUR = 48;
	private static final int JETPACK_ROCKETS = 16;  // each time the jetpack is put on

	private record Ench(ResourceKey<Enchantment> key, int level) {
	}

	/**
	 * @param name     the weapon's own name (item.gtasacraft.game.NAME), or null for a plain vanilla
	 *                 item any copy of which counts as having it
	 * @param weapon   null: ammo only
	 * @param ammo     one round's worth of ammo (as many items as its count), or null: the weapon only
	 * @param perItem  the game's rounds per ammo item (automatic guns fire a lot of them)
	 */
	private record Kit(@Nullable String name, @Nullable Item weapon, List<Ench> enchants, @Nullable Ammo ammo, int perItem) {
	}

	private interface Ammo {
		ItemStack make();
	}

	private static final Map<Integer, Kit> KITS = new HashMap<>();

	private static void kit(Kit kit, int... gameWeapons) {
		for (int w : gameWeapons) {
			KITS.put(w, kit);
		}
	}

	private static Kit melee(String name, Item item, Ench... enchants) {
		return new Kit(name, item, List.of(enchants), null, 1);
	}

	private static Kit gun(@Nullable String name, Item item, Ammo ammo, int perItem, Ench... enchants) {
		return new Kit(name, item, List.of(enchants), ammo, perItem);
	}

	private static Ammo item(Item item) {
		return () -> new ItemStack(item);
	}

	private static Ench ench(ResourceKey<Enchantment> key, int level) {
		return new Ench(key, level);
	}

	static {
		// GTA San Andreas eWeaponType -> Minecraft. Melee: the weapon only.
		kit(melee("brass_knuckles", Items.STONE_SWORD), 1);
		kit(melee("golf_club", Items.IRON_AXE), 2);
		kit(melee("nightstick", Items.WOODEN_SWORD, ench(Enchantments.KNOCKBACK, 1)), 3);
		kit(melee("knife", Items.IRON_SWORD), 4);
		kit(melee("baseball_bat", Items.STONE_AXE), 5);
		kit(melee("shovel", Items.IRON_SHOVEL), 6);
		kit(melee("pool_cue", Items.TRIDENT, ench(Enchantments.LOYALTY, 1)), 7);
		kit(melee("katana", Items.DIAMOND_SWORD, ench(Enchantments.SWEEPING_EDGE, 2)), 8);
		kit(melee("chainsaw", Items.DIAMOND_AXE, ench(Enchantments.EFFICIENCY, 5)), 9);
		kit(melee("dildo", Items.STICK, ench(Enchantments.KNOCKBACK, 2)), 10, 11, 12, 13);
		kit(melee("flowers", Items.POPPY), 14);
		kit(melee("cane", Items.WOODEN_SWORD), 15);
		// Thrown (GameThrowables): grenades, tear gas, molotovs; a satchel charge comes with its
		// detonator (GTA's 40, never picked up on its own).
		kit(new Kit(null, null, List.of(), GameThrowables::grenade, 1), 16);
		kit(new Kit(null, null, List.of(), GameThrowables::tearGas, 1), 17);
		kit(new Kit(null, null, List.of(), GameThrowables::molotov, 1), 18);
		kit(gun(GameThrowables.DETONATOR, Items.TRIPWIRE_HOOK, GameThrowables::c4, 1), 39);
		// Guns: bows and crossbows, a round an arrow (automatic ones: several rounds an arrow).
		kit(gun(null, Items.BOW, item(Items.ARROW), 1), 22, 23, 24);
		kit(gun("shotgun", Items.CROSSBOW, item(Items.ARROW), 1, ench(Enchantments.MULTISHOT, 1)), 25, 26, 27);
		kit(gun("smg", Items.CROSSBOW, item(Items.ARROW), 3, ench(Enchantments.QUICK_CHARGE, 3)), 28, 29, 32);
		kit(gun("assault_rifle", Items.CROSSBOW, item(Items.ARROW), 3, ench(Enchantments.QUICK_CHARGE, 2), ench(Enchantments.PIERCING, 3)), 30, 31);
		kit(gun("rifle", Items.BOW, item(Items.ARROW), 1, ench(Enchantments.POWER, 3)), 33);
		kit(gun("sniper_rifle", Items.BOW, item(Items.SPECTRAL_ARROW), 1, ench(Enchantments.POWER, 5), ench(Enchantments.PUNCH, 1)), 34);
		kit(gun(ROCKET_LAUNCHER, Items.BOW, item(Items.FIRE_CHARGE), 1), 35);
		kit(gun(HEAT_SEEKER, Items.CROSSBOW, GameArsenal::rocket, 1), 36);
		kit(gun("flamethrower", Items.BOW, item(Items.ARROW), 10, ench(Enchantments.FLAME, 1), ench(Enchantments.POWER, 1)), 37);
		kit(gun("minigun", Items.CROSSBOW, item(Items.ARROW), 5, ench(Enchantments.MULTISHOT, 1), ench(Enchantments.QUICK_CHARGE, 3)), 38);
		// Gear. The spray can is green dye: using it (held down) makes CJ spray with his own can.
		kit(melee(SPRAY_CAN, Items.DYE.green()), 41);
		kit(new Kit(null, Items.WATER_BUCKET, List.of(), null, 1), 42);
		kit(new Kit(null, Items.SPYGLASS, List.of(), null, 1), 43);
		kit(new Kit(null, null, List.of(), () -> PotionContents.createItemStack(Items.POTION, Potions.LONG_NIGHT_VISION), 1), 44, 45);
		// A parachute is a slow fall; the jetpack is flight: elytra, and rockets to climb with.
		kit(new Kit(null, null, List.of(), () -> PotionContents.createItemStack(Items.POTION, Potions.LONG_SLOW_FALLING), 1), 46);
		kit(new Kit(null, Items.ELYTRA, List.of(), () -> new ItemStack(Items.FIREWORK_ROCKET, JETPACK_ROCKETS), 1), Proto.GAME_JETPACK);
	}

	private GameArsenal() {
	}

	/** A firework that bursts three times on impact: a crossbow's rocket (5 + 2 × 3 damage). */
	private static ItemStack rocket() {
		ItemStack stack = new ItemStack(Items.FIREWORK_ROCKET);
		var burst = new FireworkExplosion(FireworkExplosion.Shape.LARGE_BALL, IntList.of(0xFF5A00), IntList.of(0x3A3A3A), false, false);
		stack.set(DataComponents.FIREWORKS, new Fireworks(1, List.of(burst, burst, burst)));
		return stack;
	}

	/** The kit a weapon came from (TAG), or "". */
	public static String kitOf(ItemStack stack) {
		CustomData data = stack.get(DataComponents.CUSTOM_DATA);
		return data == null ? "" : data.copyTag().getStringOr(TAG, "");
	}

	/**
	 * What this weapon shoots instead of arrows (Player.getProjectile): fire charges for the rocket
	 * launcher, rockets for the heat-seeker. Null: Minecraft's own choice.
	 */
	public static @Nullable Item ammoFor(ItemStack weapon) {
		return switch (kitOf(weapon)) {
			case ROCKET_LAUNCHER -> Items.FIRE_CHARGE;
			case HEAT_SEEKER -> Items.FIREWORK_ROCKET;
			default -> null;
		};
	}

	/**
	 * The game's player picked up {@code gameWeapon} (GTA eWeaponType, or ARMOUR) with {@code amount}
	 * rounds (armour points). Server thread.
	 */
	public static void give(ServerPlayer player, int gameWeapon, int amount) {
		if (amount == Proto.ROUNDS_LIMITED) {
			limited(player, gameWeapon);
			return;
		}
		if (!player.isAlive() || (amount < 0 && amount != Proto.ROUNDS_UNLIMITED)) {
			return;
		}
		if (gameWeapon == ARMOUR) {
			giveArmour(player, amount);
			return;
		}
		if (gameWeapon == Proto.GAME_FOOD) {
			GameFood.bought(player, amount);
			return;
		}
		if (gameWeapon == Proto.GAME_VOMIT) {
			GameFood.throwUp(player);
			return;
		}
		Kit kit = KITS.get(gameWeapon);
		if (kit == null) {
			GTASaCraft.LOG.info("GTASaCraft: game weapon {} has no Minecraft counterpart", gameWeapon);
			return;
		}
		Component got = null;
		if (kit.weapon() != null && !has(player, kit)) {
			ItemStack weapon = weapon(player, kit);
			got = weapon.getHoverName();
			add(player, weapon);
		}
		if (amount == Proto.ROUNDS_UNLIMITED) {
			unlimited(player, gameWeapon, kit, got);
			return;
		}
		int count = 0;
		if (kit.ammo() != null && amount > 0) {
			ItemStack one = kit.ammo().make();
			count = Math.max(1, amount / kit.perItem()) * one.getCount();
			got = got == null ? Component.literal(count + " × ").append(one.getHoverName())
				: Component.empty().append(got).append(" + " + count + " × ").append(one.getHoverName());
			for (int left = count; left > 0; ) {
				int n = Math.min(left, one.getMaxStackSize());
				add(player, one.copyWithCount(n));
				left -= n;
			}
		}
		if (got != null) {
			player.sendOverlayMessage(got);
			GTASaCraft.LOG.info("GTASaCraft: game weapon {} ({} rounds): gave {}", gameWeapon, amount, got.getString());
		}
	}

	/**
	 * The game gave this weapon unlimited rounds (a mission's gun): its bow or crossbow gets Infinity
	 * (marked UNLIMITED, taken off again by {@link #limited}) and the one arrow Infinity needs. Other
	 * ammo (fire charges, rockets, TNT) has no Infinity: a stack of it instead.
	 */
	private static void unlimited(ServerPlayer player, int gameWeapon, Kit kit, @Nullable Component gotWeapon) {
		if (kit.ammo() == null) {
			if (gotWeapon != null) {
				player.sendOverlayMessage(gotWeapon);
			}
			return;
		}
		ItemStack one = kit.ammo().make();
		ItemStack weapon = kit.weapon() == null ? ItemStack.EMPTY : find(player, kit);
		if (one.is(Items.ARROW) && !weapon.isEmpty()) {
			var infinity = player.registryAccess().lookupOrThrow(Registries.ENCHANTMENT).getOrThrow(Enchantments.INFINITY);
			if (weapon.getEnchantments().getLevel(infinity) == 0) {
				weapon.enchant(infinity, 1);
				CustomData.update(DataComponents.CUSTOM_DATA, weapon, tag -> tag.putBoolean(UNLIMITED, true));
			}
			if (!player.getInventory().contains(new ItemStack(Items.ARROW))) {
				add(player, new ItemStack(Items.ARROW));
			}
		} else {
			add(player, one.copyWithCount(one.getMaxStackSize()));
		}
		player.sendOverlayMessage(Component.translatable("message.gtasacraft.game.unlimited", weapon.isEmpty() ? one.getHoverName() : weapon.getHoverName()));
		GTASaCraft.LOG.info("GTASaCraft: game weapon {} with unlimited rounds: {} shoots with Infinity", gameWeapon, weapon.isEmpty() ? one.getHoverName().getString() : weapon.getHoverName().getString());
	}

	/** The game took the unlimited rounds away again: the Infinity {@link #unlimited} gave goes. */
	private static void limited(ServerPlayer player, int gameWeapon) {
		var infinity = player.registryAccess().lookupOrThrow(Registries.ENCHANTMENT).getOrThrow(Enchantments.INFINITY);
		var inventory = player.getInventory();
		for (int i = 0; i < inventory.getContainerSize(); i++) {
			ItemStack stack = inventory.getItem(i);
			CustomData data = stack.get(DataComponents.CUSTOM_DATA);
			if (data == null || !data.copyTag().getBooleanOr(UNLIMITED, false)) {
				continue;
			}
			net.minecraft.world.item.enchantment.EnchantmentHelper.updateEnchantments(stack, e -> e.removeIf(h -> h.equals(infinity)));
			CustomData.update(DataComponents.CUSTOM_DATA, stack, tag -> tag.remove(UNLIMITED));
			GTASaCraft.LOG.info("GTASaCraft: game weapon {}: unlimited rounds over, {} loses Infinity", gameWeapon, stack.getHoverName().getString());
		}
	}

	/** This kit's weapon on the player (its own by name, or a plain one), or EMPTY. */
	private static ItemStack find(Player player, Kit kit) {
		var inventory = player.getInventory();
		for (int i = 0; i < inventory.getContainerSize(); i++) {
			ItemStack stack = inventory.getItem(i);
			if (stack.is(kit.weapon()) && (kit.name() == null ? kitOf(stack).isEmpty() : kit.name().equals(kitOf(stack)))) {
				return stack;
			}
		}
		return ItemStack.EMPTY;
	}

	private static ItemStack weapon(Player player, Kit kit) {
		ItemStack stack = new ItemStack(kit.weapon());
		if (kit.name() != null) {
			stack.set(DataComponents.ITEM_NAME, Component.translatable("item.gtasacraft.game." + kit.name()));
			CompoundTag tag = new CompoundTag();
			tag.putString(TAG, kit.name());
			CustomData.set(DataComponents.CUSTOM_DATA, stack, tag);
		}
		var enchantments = player.registryAccess().lookupOrThrow(Registries.ENCHANTMENT);
		for (Ench e : kit.enchants()) {
			stack.enchant(enchantments.getOrThrow(e.key()), e.level());
		}
		return stack;
	}

	/** Already has this kit's weapon: its own (by name) anywhere on them, or any plain one. */
	private static boolean has(Player player, Kit kit) {
		return !find(player, kit).isEmpty();
	}

	private static void add(ServerPlayer player, ItemStack stack) {
		if (!player.getInventory().add(stack) && !stack.isEmpty()) {
			player.spawnAtLocation(player.level(), stack);  // a full inventory: at the player's feet
		}
	}

	/**
	 * Body armour: an iron chestplate with as much of its durability as the armour had points (a
	 * full vest, a new one). A worn iron one is mended by that much instead.
	 */
	private static void giveArmour(ServerPlayer player, int points) {
		if (points <= 0) {
			return;
		}
		float share = Math.min(points, 100) / 100.0F;
		ItemStack worn = player.getItemBySlot(EquipmentSlot.CHEST);
		if (worn.is(Items.IRON_CHESTPLATE)) {
			int mend = Math.round(worn.getMaxDamage() * share);
			worn.setDamageValue(Math.max(0, worn.getDamageValue() - mend));
			player.sendOverlayMessage(Component.translatable("message.gtasacraft.game.armour_mended", worn.getHoverName()));
			GTASaCraft.LOG.info("GTASaCraft: body armour ({} points) mended the iron chestplate", points);
			return;
		}
		ItemStack plate = new ItemStack(Items.IRON_CHESTPLATE);
		plate.setDamageValue(Math.min(plate.getMaxDamage() - 1, Math.round(plate.getMaxDamage() * (1.0F - share))));
		player.sendOverlayMessage(plate.getHoverName());
		if (worn.isEmpty()) {
			player.setItemSlot(EquipmentSlot.CHEST, plate);
		} else {
			add(player, plate);
		}
		GTASaCraft.LOG.info("GTASaCraft: body armour ({} points): gave an iron chestplate", points);
	}
}
