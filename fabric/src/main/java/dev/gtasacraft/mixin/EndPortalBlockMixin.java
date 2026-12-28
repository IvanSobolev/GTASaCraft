package dev.gtasacraft.mixin;

import dev.gtasacraft.link.SkyLink;
import dev.gtasacraft.world.SkyPortals;
import net.minecraft.core.BlockPos;
import net.minecraft.server.level.ServerLevel;
import net.minecraft.server.level.ServerPlayer;
import net.minecraft.world.entity.Entity;
import net.minecraft.world.level.Level;
import net.minecraft.world.level.block.EndPortalBlock;
import net.minecraft.world.level.portal.TeleportTransition;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfoReturnable;

/** Out of the End, the player comes back to the portal at Area 69 (not Minecraft's spawn in the void). */
@Mixin(EndPortalBlock.class)
public abstract class EndPortalBlockMixin {
	@Inject(method = "getPortalDestination", at = @At("HEAD"), cancellable = true)
	private void gtasacraft$backToArea69(ServerLevel level, Entity entity, BlockPos pos, CallbackInfoReturnable<TeleportTransition> cir) {
		if (level.dimension() == Level.END && entity instanceof ServerPlayer player && SkyLink.active()) {
			TeleportTransition back = SkyPortals.backFromEnd(level.getServer(), player);
			if (back != null) {
				cir.setReturnValue(back);
			}
		}
	}
}
