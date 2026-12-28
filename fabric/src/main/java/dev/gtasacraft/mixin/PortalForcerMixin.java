package dev.gtasacraft.mixin;

import dev.gtasacraft.world.SkyPortals;
import java.util.Optional;
import net.minecraft.core.BlockPos;
import net.minecraft.core.Direction;
import net.minecraft.server.level.ServerLevel;
import net.minecraft.util.BlockUtil;
import net.minecraft.world.level.portal.PortalForcer;
import org.spongepowered.asm.mixin.Final;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.Shadow;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfoReturnable;

/** A nether portal's exit into the game's world stands on the game's ground (SkyPortals). */
@Mixin(PortalForcer.class)
public abstract class PortalForcerMixin {
	@Shadow
	@Final
	private ServerLevel level;

	@Inject(method = "createPortal", at = @At("HEAD"), cancellable = true)
	private void gtasacraft$onGameGround(BlockPos pos, Direction.Axis axis, CallbackInfoReturnable<Optional<BlockUtil.FoundRectangle>> cir) {
		Optional<BlockUtil.FoundRectangle> built = SkyPortals.createOnGround(this.level, pos, axis);
		if (built != null) {
			cir.setReturnValue(built);
		}
	}
}
