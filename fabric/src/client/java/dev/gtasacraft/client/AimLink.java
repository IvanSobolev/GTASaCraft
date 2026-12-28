package dev.gtasacraft.client;

import dev.gtasacraft.combat.SkyrimActorEntity;
import dev.gtasacraft.link.Proto;
import dev.gtasacraft.link.SkyLink;
import dev.gtasacraft.world.SkyClip;
import net.minecraft.client.Minecraft;
import net.minecraft.tags.ItemTags;
import net.minecraft.world.entity.projectile.ProjectileUtil;
import net.minecraft.world.item.BowItem;
import net.minecraft.world.item.CrossbowItem;
import net.minecraft.world.item.ItemStack;
import net.minecraft.world.item.Items;
import net.minecraft.world.phys.AABB;
import net.minecraft.world.phys.HitResult;
import net.minecraft.world.phys.Vec3;

/**
 * Who the player aims at, for the game's own reactions to being aimed at (GTA: hands up, run,
 * or fight back). The game's aiming (its right mouse button) is off while Minecraft drives;
 * aiming is Minecraft's instead: a drawn bow, a loaded crossbow or a raised trident with the
 * crosshair on an actor, or a melee weapon swung at one.
 */
public final class AimLink {
	private static final double RANGED_REACH = 48.0;
	private static final double MELEE_REACH = 6.0;
	private static final int SWING_TICKS = 30;  // a swing counts as aiming this long
	private static final int REPEAT_TICKS = 10; // the same target again, while it lasts

	private static final int LONG_AGO = 1000;

	private static int sinceSwing = LONG_AGO;
	private static int lastTarget;
	private static int sinceSent = LONG_AGO;

	private AimLink() {
	}

	public static void tick(Minecraft minecraft) {
		var player = minecraft.player;
		sinceSent = Math.min(sinceSent + 1, LONG_AGO);
		// Proxies in a friend's world are the host's actors, not ours.
		if (player == null || minecraft.getSingleplayerServer() == null || !SkyClient.linked() || minecraft.gui.screen() != null) {
			sinceSwing = LONG_AGO;
			return;
		}
		ItemStack held = player.getMainHandItem();
		boolean melee = held.is(ItemTags.SWORDS) || held.is(ItemTags.AXES) || held.is(Items.MACE) || held.is(Items.TRIDENT);
		sinceSwing = melee && player.isSwinging() ? 0 : Math.min(sinceSwing + 1, LONG_AGO);
		ItemStack using = player.isUsingItem() ? player.getUseItem() : ItemStack.EMPTY;
		boolean ranged = using.getItem() instanceof BowItem || using.is(Items.TRIDENT) || using.getItem() instanceof CrossbowItem
			|| held.getItem() instanceof CrossbowItem && CrossbowItem.isCharged(held);
		boolean swung = melee && sinceSwing <= SWING_TICKS;
		if (!ranged && !swung) {
			return;
		}

		double reach = ranged ? RANGED_REACH : MELEE_REACH;
		Vec3 eye = player.getEyePosition();
		Vec3 end = eye.add(player.getViewVector(1.0F).scale(reach));
		AABB around = player.getBoundingBox().expandTowards(end.subtract(eye)).inflate(1.0);
		var hit = ProjectileUtil.getEntityHitResult(player, eye, end, around,
			e -> e instanceof SkyrimActorEntity actor && !actor.isVehicleBox() && actor.formId() != 0, reach * reach);
		if (hit == null || !(hit.getEntity() instanceof SkyrimActorEntity actor)) {
			return;
		}
		// Not through a wall: Minecraft's blocks or the game's own geometry.
		Vec3 at = hit.getLocation();
		var block = player.level().clip(new net.minecraft.world.level.ClipContext(eye, at, net.minecraft.world.level.ClipContext.Block.COLLIDER,
			net.minecraft.world.level.ClipContext.Fluid.NONE, player));
		if (block.getType() != HitResult.Type.MISS || SkyClip.cast(eye, at) != null) {
			return;
		}
		int target = actor.formId();
		if (target == lastTarget && sinceSent < REPEAT_TICKS) {
			return;
		}
		lastTarget = target;
		sinceSent = 0;
		SkyLink.pushEvent(Proto.EV_AIM_AT, target, (float) eye.distanceTo(at), 0.0F, 0.0F, 0.0F, 0);
	}
}
