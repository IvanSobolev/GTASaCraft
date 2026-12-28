package dev.gtasacraft.mixin;

import dev.gtasacraft.world.SkyPath;
import net.minecraft.core.BlockPos;
import net.minecraft.world.entity.ai.navigation.PathNavigation;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfoReturnable;

/**
 * A spot on the game's ground is somewhere a mob can go: wandering (random stroll), fleeing and
 * the like only pick destinations with something solid under them.
 */
@Mixin(PathNavigation.class)
public abstract class PathNavigationMixin {
	@Inject(method = "isStableDestination", at = @At("RETURN"), cancellable = true)
	private void gtasacraft$gameGroundIsStable(BlockPos pos, CallbackInfoReturnable<Boolean> cir) {
		if (!cir.getReturnValueZ() && SkyPath.supported(pos)) {
			cir.setReturnValue(true);
		}
	}
}
