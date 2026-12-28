package dev.gtasacraft.mixin;

import dev.gtasacraft.combat.SkyrimActorEntity;
import net.minecraft.world.entity.Entity;
import net.minecraft.world.entity.monster.warden.Warden;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfoReturnable;

/**
 * Wardens choose their targets with their own brain (vibrations, sniffing, anger), not the target
 * goals MobMixin adds: a box of a GTA vehicle is no one for them to hunt, wrecked or not.
 */
@Mixin(Warden.class)
public abstract class WardenMixin {
	@Inject(method = "canTargetEntity", at = @At("HEAD"), cancellable = true)
	private void gtasacraft$notVehicles(Entity entity, CallbackInfoReturnable<Boolean> cir) {
		if (entity instanceof SkyrimActorEntity proxy && proxy.isVehicleBox()) {
			cir.setReturnValue(false);
		}
	}
}
