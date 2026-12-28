package dev.gtasacraft.combat;

import dev.gtasacraft.GTASaCraft;
import dev.gtasacraft.link.Proto;
import dev.gtasacraft.link.SkyLink;
import java.util.List;
import java.util.Optional;
import net.fabricmc.fabric.api.event.player.UseBlockCallback;
import net.fabricmc.fabric.api.event.player.UseItemCallback;
import net.minecraft.core.BlockPos;
import net.minecraft.core.Direction;
import net.minecraft.core.component.DataComponents;
import net.minecraft.nbt.CompoundTag;
import net.minecraft.network.chat.Component;
import net.minecraft.server.level.ServerLevel;
import net.minecraft.sounds.SoundEvents;
import net.minecraft.sounds.SoundSource;
import net.minecraft.world.InteractionHand;
import net.minecraft.world.InteractionResult;
import net.minecraft.world.effect.MobEffectInstance;
import net.minecraft.world.effect.MobEffects;
import net.minecraft.world.entity.Entity;
import net.minecraft.world.entity.LivingEntity;
import net.minecraft.world.entity.item.PrimedTnt;
import net.minecraft.world.entity.player.Player;
import net.minecraft.world.entity.projectile.throwableitemprojectile.ThrowableItemProjectile;
import net.minecraft.world.item.ItemStack;
import net.minecraft.world.item.Items;
import net.minecraft.world.item.alchemy.PotionContents;
import net.minecraft.world.item.component.CustomData;
import net.minecraft.world.level.Level;
import net.minecraft.world.level.block.BaseFireBlock;
import net.minecraft.world.level.block.LevelEvent;
import net.minecraft.world.phys.AABB;
import net.minecraft.world.phys.HitResult;
import net.minecraft.world.phys.Vec3;

/**
 * The game's thrown weapons, made of Minecraft's own throwables (GameArsenal hands them out, tagged
 * by kit): a grenade is a snowball that lands as lit TNT, a molotov a splash bottle that sets
 * Minecraft's blocks and the game's ground alight, tear gas a lingering cloud, and a satchel charge
 * (C4) a snowball whose TNT stays where it lands until its detonator (a tripwire hook) sets it off.
 * The blasts and the fire are Minecraft's (and, through the link, the game's) own.
 */
public final class GameThrowables {
	public static final String GRENADE = "grenade";
	public static final String MOLOTOV = "molotov";
	public static final String TEAR_GAS = "tear_gas";
	public static final String C4 = "c4";
	public static final String DETONATOR = "detonator";
	/** Entity tag on a C4's TNT until its detonator sets it off (saved with it). */
	private static final String ARMED_C4 = "gtasacraft_c4";
	private static final int GRENADE_FUSE = 20;  // ticks from landing
	private static final int C4_HELD_FUSE = 80;  // kept there while armed
	private static final double DETONATOR_RANGE = 200.0;
	private static final double MOLOTOV_RADIUS = 2.5;
	private static final int MOLOTOV_COLOUR = 0xE0661A;
	private static final int TEAR_GAS_COLOUR = 0xC8CCB4;

	private GameThrowables() {
	}

	public static void init() {
		UseItemCallback.EVENT.register((player, level, hand) -> detonate(player, level, hand));
		// A tripwire hook is placeable: on a block too it's the detonator, not a hook.
		UseBlockCallback.EVENT.register((player, level, hand, hit) -> detonate(player, level, hand));
	}

	static ItemStack grenade() {
		return tagged(new ItemStack(Items.SNOWBALL), GRENADE);
	}

	static ItemStack c4() {
		return tagged(new ItemStack(Items.SNOWBALL), C4);
	}

	static ItemStack molotov() {
		ItemStack stack = new ItemStack(Items.SPLASH_POTION);
		stack.set(DataComponents.POTION_CONTENTS, new PotionContents(Optional.empty(), Optional.of(MOLOTOV_COLOUR), List.of(), Optional.empty()));
		return tagged(stack, MOLOTOV);
	}

	/** Tear gas chokes and blinds: poison, slowness, nausea and blindness in a cloud that lingers. */
	static ItemStack tearGas() {
		ItemStack stack = new ItemStack(Items.LINGERING_POTION);
		stack.set(DataComponents.POTION_CONTENTS, new PotionContents(Optional.empty(), Optional.of(TEAR_GAS_COLOUR), List.of(
			new MobEffectInstance(MobEffects.POISON, 200), new MobEffectInstance(MobEffects.SLOWNESS, 240, 1),
			new MobEffectInstance(MobEffects.NAUSEA, 300), new MobEffectInstance(MobEffects.BLINDNESS, 160)
		), Optional.empty()));
		return tagged(stack, TEAR_GAS);
	}

	private static ItemStack tagged(ItemStack stack, String kit) {
		stack.set(DataComponents.ITEM_NAME, Component.translatable("item.gtasacraft.game." + kit));
		CompoundTag tag = new CompoundTag();
		tag.putString(GameArsenal.TAG, kit);
		CustomData.set(DataComponents.CUSTOM_DATA, stack, tag);
		return stack;
	}

	/**
	 * A snowball landed (server): a grenade becomes TNT about to go off, a C4 charge TNT that stays put
	 * (on walls and ceilings too) until detonated. True if it was one of ours (used up).
	 */
	public static boolean snowballLanded(ThrowableItemProjectile ball, HitResult hit) {
		String kit = GameArsenal.kitOf(ball.getItem());
		if (!(ball.level() instanceof ServerLevel level) || !(kit.equals(GRENADE) || kit.equals(C4))) {
			return false;
		}
		Vec3 at = landing(ball, hit);
		LivingEntity owner = ball.getOwner() instanceof LivingEntity living ? living : null;
		PrimedTnt tnt = new PrimedTnt(level, at.x, at.y, at.z, owner);
		tnt.setDeltaMovement(Vec3.ZERO);
		if (kit.equals(C4)) {
			tnt.setFuse(C4_HELD_FUSE);
			tnt.setNoGravity(true);
			tnt.addTag(ARMED_C4);
			level.playSound(null, at.x, at.y, at.z, SoundEvents.TRIPWIRE_CLICK_OFF, SoundSource.PLAYERS, 1.0F, 0.6F);
		} else {
			tnt.setFuse(GRENADE_FUSE);
			level.playSound(null, at.x, at.y, at.z, SoundEvents.TNT_PRIMED, SoundSource.PLAYERS, 1.0F, 1.2F);
		}
		level.addFreshEntity(tnt);
		ball.discard();
		return true;
	}

	/**
	 * A splash bottle broke (server): a molotov's fire on Minecraft's blocks where fire can stand,
	 * on whoever is in it, and on the game's ground (Proto.EV_FIRE: GTA's molotov fire). True if it
	 * was one (no potion splash then).
	 */
	public static boolean potionLanded(ThrowableItemProjectile potion, HitResult hit) {
		if (!(potion.level() instanceof ServerLevel level) || !MOLOTOV.equals(GameArsenal.kitOf(potion.getItem()))) {
			return false;
		}
		Vec3 at = landing(potion, hit);
		BlockPos centre = BlockPos.containing(at);
		level.levelEvent(LevelEvent.PARTICLES_SPELL_POTION_SPLASH, centre, MOLOTOV_COLOUR);
		int r = (int) Math.ceil(MOLOTOV_RADIUS);
		for (BlockPos pos : BlockPos.betweenClosed(centre.offset(-r, -1, -r), centre.offset(r, 1, r))) {
			if (pos.distToCenterSqr(at) <= MOLOTOV_RADIUS * MOLOTOV_RADIUS && level.getBlockState(pos).isAir()
				&& level.getRandom().nextFloat() < 0.7F && BaseFireBlock.canBePlacedAt(level, pos, Direction.UP)) {
				level.setBlockAndUpdate(pos, BaseFireBlock.getState(level, pos));
			}
		}
		for (LivingEntity e : level.getEntitiesOfClass(LivingEntity.class, new AABB(at, at).inflate(MOLOTOV_RADIUS, 1.5, MOLOTOV_RADIUS),
			e -> !(e instanceof SkyrimActorEntity))) {
			e.igniteForSeconds(8.0F);  // the game's people burn in its own fire
		}
		if (SkyLink.active() && level.dimension() == Level.OVERWORLD) {
			int flags = potion.getOwner() instanceof Player ? Proto.EXPLOSION_BY_PLAYER : 0;
			SkyLink.pushEvent(Proto.EV_FIRE, 0, (float) at.x, (float) at.y, (float) at.z, (float) MOLOTOV_RADIUS, flags);
		}
		potion.discard();
		return true;
	}

	/** Armed C4 holds its fuse: it only goes off when detonated. */
	public static boolean holdsFuse(PrimedTnt tnt) {
		return tnt.entityTags().contains(ARMED_C4);
	}

	public static int heldFuse() {
		return C4_HELD_FUSE;
	}

	/** Just short of where it hit, so the TNT isn't inside the block or the game's wall. */
	private static Vec3 landing(Entity projectile, HitResult hit) {
		Vec3 motion = projectile.getDeltaMovement();
		Vec3 back = motion.lengthSqr() > 1.0E-6 ? motion.normalize().scale(0.3) : Vec3.ZERO;
		return hit.getLocation().subtract(back);
	}

	/** The detonator: every armed C4 of its holder's (in loaded chunks around them) goes off. */
	private static InteractionResult detonate(Player player, Level level, InteractionHand hand) {
		if (!DETONATOR.equals(GameArsenal.kitOf(player.getItemInHand(hand)))) {
			return InteractionResult.PASS;
		}
		if (level instanceof ServerLevel server) {
			List<PrimedTnt> charges = server.getEntitiesOfClass(PrimedTnt.class, player.getBoundingBox().inflate(DETONATOR_RANGE),
				t -> holdsFuse(t) && t.getOwner() == player);
			for (PrimedTnt t : charges) {
				t.removeTag(ARMED_C4);
				t.setFuse(1);
			}
			server.playSound(null, player.getX(), player.getY(), player.getZ(), SoundEvents.TRIPWIRE_CLICK_ON, SoundSource.PLAYERS, 1.0F, 1.4F);
			GTASaCraft.LOG.info("GTASaCraft: detonator set off {} C4 charge(s)", charges.size());
		}
		return InteractionResult.SUCCESS;
	}
}
