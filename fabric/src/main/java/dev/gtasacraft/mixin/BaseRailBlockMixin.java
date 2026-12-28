package dev.gtasacraft.mixin;

import dev.gtasacraft.world.SkyTrains;
import net.minecraft.core.BlockPos;
import net.minecraft.world.level.Level;
import net.minecraft.world.level.block.BaseRailBlock;
import net.minecraft.world.level.block.state.BlockState;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfo;

/** A rail placed on the game's railway where it was dug out mends it (SkyTrains). */
@Mixin(BaseRailBlock.class)
public abstract class BaseRailBlockMixin {
	@Inject(method = "onPlace", at = @At("TAIL"))
	private void gtasacraft$railPlaced(BlockState state, Level level, BlockPos pos, BlockState oldState, boolean movedByPiston, CallbackInfo ci) {
		if (!movedByPiston && !oldState.is(state.getBlock())) {
			SkyTrains.railPlaced(level, pos);
		}
	}
}
