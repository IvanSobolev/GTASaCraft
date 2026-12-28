package dev.gtasacraft.mixin;

import dev.gtasacraft.world.SkyPath;
import net.minecraft.core.BlockPos;
import net.minecraft.world.level.BlockGetter;
import net.minecraft.world.level.pathfinder.PathType;
import net.minecraft.world.level.pathfinder.PathfindingContext;
import net.minecraft.world.level.pathfinder.WalkNodeEvaluator;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfoReturnable;

/**
 * Mobs walk on the game's ground (SkyPath): a free cell it holds up is WALKABLE, and a node's floor
 * is the ground's real height there. Costs, jumps, drops and dangers stay vanilla's.
 */
@Mixin(WalkNodeEvaluator.class)
public abstract class WalkNodeEvaluatorMixin {
	@Inject(
		method = "getPathTypeStatic(Lnet/minecraft/world/level/pathfinder/PathfindingContext;Lnet/minecraft/core/BlockPos$MutableBlockPos;)Lnet/minecraft/world/level/pathfinder/PathType;",
		at = @At("RETURN"),
		cancellable = true
	)
	private static void gtasacraft$gameGround(PathfindingContext context, BlockPos.MutableBlockPos pos, CallbackInfoReturnable<PathType> cir) {
		if (cir.getReturnValue() == PathType.OPEN && SkyPath.supported(pos)) {
			cir.setReturnValue(PathType.WALKABLE);
		}
	}

	@Inject(method = "getFloorLevel(Lnet/minecraft/world/level/BlockGetter;Lnet/minecraft/core/BlockPos;)D", at = @At("RETURN"), cancellable = true)
	private static void gtasacraft$gameFloor(BlockGetter level, BlockPos pos, CallbackInfoReturnable<Double> cir) {
		double floor = SkyPath.floor(pos);
		if (!Double.isNaN(floor) && floor > cir.getReturnValueD()) {
			cir.setReturnValue(floor);
		}
	}
}
