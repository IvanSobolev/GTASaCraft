package dev.gtasacraft.client.mixin;

import dev.gtasacraft.client.SkyClient;
import dev.gtasacraft.link.Proto;
import dev.gtasacraft.link.SkyLink;
import net.minecraft.client.Minecraft;
import net.minecraft.client.Screenshot;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfo;

/**
 * A screenshot (F2) taken through a spyglass is the game's camera taking a photo (GTA: the camera
 * is Minecraft's spyglass, GameArsenal), so its photo missions and snapshots count it.
 */
@Mixin(Screenshot.class)
public abstract class ScreenshotMixin {
	@Inject(method = "grab(Lnet/minecraft/client/Minecraft;Z)V", at = @At("HEAD"))
	private static void gtasacraft$photo(Minecraft minecraft, boolean panorama, CallbackInfo ci) {
		var player = minecraft.player;
		if (player != null && player.isScoping() && minecraft.getSingleplayerServer() != null && SkyClient.linked()) {
			SkyLink.pushEvent(Proto.EV_PHOTO, 0, 0.0F, 0.0F, 0.0F, 0.0F, 0);
		}
	}
}
