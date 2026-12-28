package dev.gtasacraft.mixin;

import dev.gtasacraft.world.SkyCollision;
import dev.gtasacraft.world.SkyPath;
import net.minecraft.core.BlockPos;
import net.minecraft.world.level.pathfinder.PathType;
import net.minecraft.world.level.pathfinder.PathfindingContext;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfoReturnable;

/**
 * Mobs plan their walks around the game's solid geometry (SkyPath): to the pathfinder those cells
 * are BLOCKED, like a wall of blocks. See WalkNodeEvaluatorMixin for the ground they walk on.
 */
@Mixin(PathfindingContext.class)
public abstract class PathfindingContextMixin {
	@Inject(method = "getPathTypeFromState", at = @At("HEAD"), cancellable = true)
	private void gtasacraft$gameSolid(int x, int y, int z, CallbackInfoReturnable<PathType> cir) {
		// Ahead of the level-wide cache: the game's geometry arrives and changes without block updates.
		if (SkyCollision.active() && SkyPath.blocked(new BlockPos(x, y, z))) {
			cir.setReturnValue(PathType.BLOCKED);
		}
	}
}
