package dev.gtasacraft.mixin;

import dev.gtasacraft.world.SkyPath;
import net.minecraft.core.BlockPos;
import net.minecraft.world.entity.ai.navigation.GroundPathNavigation;
import net.minecraft.world.level.chunk.LevelChunk;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfoReturnable;

/**
 * A path to something standing on the game's ground ends on that ground. Vanilla moves a target in
 * the air down to the first block, and the game's ground is air to it: the target sank to the
 * bottom of the world and no path was found.
 */
@Mixin(GroundPathNavigation.class)
public abstract class GroundPathNavigationMixin {
	@Inject(method = "findSurfacePosition", at = @At("HEAD"), cancellable = true)
	private void gtasacraft$gameSurface(LevelChunk chunk, BlockPos pos, int reach, CallbackInfoReturnable<BlockPos> cir) {
		BlockPos surface = SkyPath.surface(chunk, pos);
		if (surface != null) {
			cir.setReturnValue(surface);
		}
	}
}
