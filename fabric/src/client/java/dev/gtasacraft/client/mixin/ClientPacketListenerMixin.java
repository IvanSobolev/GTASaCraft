package dev.gtasacraft.client.mixin;

import dev.gtasacraft.client.SkyClient;
import net.minecraft.client.multiplayer.ClientPacketListener;
import net.minecraft.network.protocol.game.ClientboundPlayerPositionPacket;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfo;

/**
 * The server put our player somewhere. Through a portal the new player object first stands where
 * the old one went in; only this says where it came out (SkyClient waits for it).
 */
@Mixin(ClientPacketListener.class)
public abstract class ClientPacketListenerMixin {
	@Inject(method = "handleMovePlayer", at = @At("TAIL"))
	private void gtasacraft$placed(ClientboundPlayerPositionPacket packet, CallbackInfo ci) {
		SkyClient.serverPlacedPlayer();
	}
}
