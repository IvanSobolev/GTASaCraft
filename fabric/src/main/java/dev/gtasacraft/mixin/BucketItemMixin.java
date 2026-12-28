package dev.gtasacraft.mixin;

import dev.gtasacraft.world.SkyDouse;
import dev.gtasacraft.world.SkyWater;
import net.minecraft.core.BlockPos;
import net.minecraft.sounds.SoundEvents;
import net.minecraft.stats.Stats;
import net.minecraft.world.InteractionHand;
import net.minecraft.world.InteractionResult;
import net.minecraft.world.entity.LivingEntity;
import net.minecraft.world.entity.player.Player;
import net.minecraft.world.item.BucketItem;
import net.minecraft.world.item.ItemStack;
import net.minecraft.world.item.ItemUtils;
import net.minecraft.world.item.Items;
import net.minecraft.world.level.ClipContext;
import net.minecraft.world.level.Level;
import net.minecraft.world.level.gameevent.GameEvent;
import net.minecraft.world.level.material.Fluid;
import net.minecraft.world.level.material.Fluids;
import net.minecraft.world.phys.BlockHitResult;
import net.minecraft.world.phys.HitResult;
import net.minecraft.world.phys.Vec3;
import org.spongepowered.asm.mixin.Final;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.Shadow;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfoReturnable;

/**
 * Buckets and the game's water: an empty bucket fills from the game's sea, rivers and pools
 * (SkyWater: no Minecraft blocks there) as from any water source; water poured out puts the
 * game's fires out around it (SkyDouse). The rest is vanilla's bucket.
 */
@Mixin(BucketItem.class)
public abstract class BucketItemMixin {
	@Shadow
	@Final
	protected Fluid content;

	@Inject(method = "use", at = @At("HEAD"), cancellable = true)
	private void gtasacraft$fillFromGameWater(Level level, Player player, InteractionHand hand, CallbackInfoReturnable<InteractionResult> cir) {
		if (this.content != Fluids.EMPTY || !SkyWater.active()) {
			return;
		}
		Vec3 eye = player.getEyePosition();
		Vec3 look = player.getViewVector(1.0F);
		double reach = player.blockInteractionRange();
		// The nearest Minecraft block or water source along the look decides first.
		BlockHitResult block = level.clip(new ClipContext(eye, eye.add(look.scale(reach)), ClipContext.Block.OUTLINE, ClipContext.Fluid.SOURCE_ONLY, player));
		double blockDist = block.getType() == HitResult.Type.MISS ? reach : block.getLocation().distanceTo(eye);
		for (double t = 0.0; t <= blockDist; t += 0.1) {
			Vec3 p = eye.add(look.scale(t));
			double surface = SkyWater.surfaceAt((int) Math.floor(p.x), (int) Math.floor(p.z));
			if (Double.isNaN(surface) || p.y > surface) {
				continue;
			}
			ItemStack stack = player.getItemInHand(hand);
			player.awardStat(Stats.ITEM_USED.get((BucketItem) (Object) this));
			player.playSound(SoundEvents.BUCKET_FILL, 1.0F, 1.0F);
			level.gameEvent(player, GameEvent.FLUID_PICKUP, BlockPos.containing(p));
			ItemStack filled = ItemUtils.createFilledResult(stack, player, new ItemStack(Items.WATER_BUCKET));
			cir.setReturnValue(InteractionResult.SUCCESS.heldItemTransformedTo(filled));
			return;
		}
	}

	@Inject(method = "emptyContents", at = @At("RETURN"))
	private void gtasacraft$douse(LivingEntity user, Level level, BlockPos pos, BlockHitResult hit, CallbackInfoReturnable<Boolean> cir) {
		if (cir.getReturnValueZ() && this.content == Fluids.WATER) {
			SkyDouse.at(level, pos, 3.0F);
		}
	}
}
