package dev.gtasacraft.combat;

import dev.gtasacraft.GTASaCraft;
import dev.gtasacraft.link.Proto;
import java.util.List;
import net.minecraft.core.component.DataComponents;
import net.minecraft.core.particles.ParticleTypes;
import net.minecraft.nbt.CompoundTag;
import net.minecraft.network.chat.Component;
import net.minecraft.server.level.ServerLevel;
import net.minecraft.server.level.ServerPlayer;
import net.minecraft.sounds.SoundEvents;
import net.minecraft.sounds.SoundSource;
import net.minecraft.world.effect.MobEffectInstance;
import net.minecraft.world.effect.MobEffects;
import net.minecraft.world.item.Item;
import net.minecraft.world.item.ItemStack;
import net.minecraft.world.item.Items;
import net.minecraft.world.item.component.CustomData;
import net.minecraft.world.phys.Vec3;

/**
 * The game's fast food in Minecraft's terms (GTA: gtacraft::Shops). A meal bought in a restaurant
 * is Minecraft food (a burger joint's beef, a chicken place's chicken, a pizzeria's bread and pie),
 * as much as the meal cost, eaten the Minecraft way. When the game's player throws up (GTA's own
 * vomiting after too many meals), so does Minecraft's: every bit of the restaurants' food still on
 * them is gone, with a little health.
 */
public final class GameFood {
	/** CUSTOM_DATA key marking food bought in the game: what throwing up takes. */
	public static final String TAG = "gtasacraft_fast_food";
	private static final float VOMIT_DAMAGE = 3.0F;

	private GameFood() {
	}

	/** The game's player bought a meal: {@code code} = restaurant * 1000 + price. Server thread. */
	public static void bought(ServerPlayer player, int code) {
		int restaurant = code / 1000, price = code % 1000;
		int size = price <= 3 ? 1 : price <= 7 ? 2 : 3;
		List<ItemStack> meal = meal(restaurant, size);
		Component got = Component.empty();
		for (int i = 0; i < meal.size(); i++) {
			ItemStack stack = meal.get(i);
			got = got.copy().append(i == 0 ? "" : " + ").append(stack.getCount() + " × ").append(stack.getHoverName());
			add(player, mark(stack));
		}
		player.sendOverlayMessage(got);
		GTASaCraft.LOG.info("GTASaCraft: a ${} meal (restaurant {}): gave {}", price, restaurant, got.getString());
	}

	private static List<ItemStack> meal(int restaurant, int size) {
		return switch (restaurant) {
			case Proto.FOOD_CHICKEN -> switch (size) {
				case 1 -> List.of(new ItemStack(Items.COOKED_CHICKEN));
				case 2 -> List.of(new ItemStack(Items.COOKED_CHICKEN, 2), new ItemStack(Items.BAKED_POTATO));
				default -> List.of(new ItemStack(Items.COOKED_CHICKEN, 4));
			};
			case Proto.FOOD_PIZZA -> switch (size) {
				case 1 -> List.of(new ItemStack(Items.BREAD, 2));
				case 2 -> List.of(new ItemStack(Items.PUMPKIN_PIE), new ItemStack(Items.BREAD));
				default -> List.of(new ItemStack(Items.PUMPKIN_PIE, 2), new ItemStack(Items.BREAD, 2));
			};
			default -> switch (size) {  // a burger joint's, or one we don't know
				case 1 -> List.of(new ItemStack(Items.BREAD), new ItemStack(Items.COOKED_BEEF));
				case 2 -> List.of(new ItemStack(Items.COOKED_BEEF, 2), new ItemStack(Items.BAKED_POTATO));
				default -> List.of(new ItemStack(Items.COOKED_BEEF, 3), new ItemStack(Items.BAKED_POTATO, 2));
			};
		};
	}

	private static ItemStack mark(ItemStack stack) {
		CompoundTag tag = new CompoundTag();
		tag.putBoolean(TAG, true);
		CustomData.set(DataComponents.CUSTOM_DATA, stack, tag);
		return stack;
	}

	private static boolean bought(ItemStack stack) {
		CustomData data = stack.get(DataComponents.CUSTOM_DATA);
		return data != null && data.copyTag().getBooleanOr(TAG, false);
	}

	private static void add(ServerPlayer player, ItemStack stack) {
		if (!player.getInventory().add(stack) && !stack.isEmpty()) {
			player.spawnAtLocation(player.level(), stack);
		}
	}

	/** The game's player threw up: all the bought food goes, and some health and hunger with it. */
	public static void throwUp(ServerPlayer player) {
		var inventory = player.getInventory();
		int lost = 0;
		for (int i = 0; i < inventory.getContainerSize(); i++) {
			ItemStack stack = inventory.getItem(i);
			if (!stack.isEmpty() && bought(stack)) {
				lost += stack.getCount();
				inventory.setItem(i, ItemStack.EMPTY);
			}
		}
		ServerLevel level = player.level();
		float damage = Math.min(VOMIT_DAMAGE, player.getHealth() - 1.0F);  // sick, not dead
		if (damage > 0.0F) {
			player.hurtServer(level, level.damageSources().starve(), damage);
		}
		var food = player.getFoodData();
		food.setFoodLevel(Math.max(2, food.getFoodLevel() - 6));
		food.setSaturation(0.0F);
		player.addEffect(new MobEffectInstance(MobEffects.NAUSEA, 10 * 20, 0));
		player.addEffect(new MobEffectInstance(MobEffects.HUNGER, 20 * 20, 1));

		Vec3 mouth = player.getEyePosition().subtract(0.0, 0.15, 0.0);
		Vec3 look = player.getLookAngle();
		for (int i = 0; i < 24; i++) {
			double spread = 0.15;
			double vx = look.x * 0.35 + (level.getRandom().nextDouble() - 0.5) * spread;
			double vy = look.y * 0.35 - 0.1 + (level.getRandom().nextDouble() - 0.5) * spread;
			double vz = look.z * 0.35 + (level.getRandom().nextDouble() - 0.5) * spread;
			level.sendParticles(i % 3 == 0 ? ParticleTypes.SNEEZE : ParticleTypes.ITEM_SLIME, mouth.x, mouth.y, mouth.z, 0, vx, vy, vz, 1.0);
		}
		level.playSound(null, player.getX(), player.getY(), player.getZ(), SoundEvents.LLAMA_SPIT, SoundSource.PLAYERS, 1.0F, 0.6F);
		level.playSound(null, player.getX(), player.getY(), player.getZ(), SoundEvents.PANDA_SNEEZE, SoundSource.PLAYERS, 0.8F, 0.5F);
		player.sendOverlayMessage(Component.translatable("message.gtasacraft.game.threw_up"));
		GTASaCraft.LOG.info("GTASaCraft: the game's player threw up: {} bought food items gone", lost);
	}
}
