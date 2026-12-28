package dev.gtasacraft.client.mixin;

import dev.gtasacraft.client.SkyClient;
import net.minecraft.client.renderer.GameRenderer;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfo;

/**
 * No first-person hand while the game shows its own camera (GTA: CJ driving a vehicle): it would
 * float in front of GTA's car camera. Minecraft's HUD stays.
 */
@Mixin(GameRenderer.class)
public abstract class GameRendererHandMixin {
	@Inject(method = "renderItemInHand", at = @At("HEAD"), cancellable = true)
	private void gtasacraft$noHandInGameCamera(CallbackInfo ci) {
		if (SkyClient.linked() && SkyClient.sky().hudOnly()) {
			ci.cancel();
		}
	}
}
