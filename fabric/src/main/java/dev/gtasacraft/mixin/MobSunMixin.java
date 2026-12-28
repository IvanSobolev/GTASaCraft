package dev.gtasacraft.mixin;

import dev.gtasacraft.world.SkyPath;
import net.minecraft.core.BlockPos;
import net.minecraft.world.entity.Mob;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfoReturnable;

/**
 * Zombies, skeletons and other undead don't burn in daylight under the game's roofs. Vanilla asks
 * whether the sky is visible from the block map, where the game's buildings are all air.
 */
@Mixin(Mob.class)
public abstract class MobSunMixin {
	@Inject(method = "isSunBurnTick", at = @At("RETURN"), cancellable = true)
	private void gtasacraft$shadedByGame(CallbackInfoReturnable<Boolean> cir) {
		if (cir.getReturnValueZ()) {
			Mob self = (Mob) (Object) this;
			if (SkyPath.roofed(BlockPos.containing(self.getX(), self.getEyeY(), self.getZ()))) {
				cir.setReturnValue(false);
			}
		}
	}
}
