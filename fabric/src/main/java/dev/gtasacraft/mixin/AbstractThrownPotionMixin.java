package dev.gtasacraft.mixin;

import dev.gtasacraft.combat.GameThrowables;
import net.minecraft.world.entity.projectile.throwableitemprojectile.AbstractThrownPotion;
import net.minecraft.world.phys.HitResult;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfo;

/** The game's molotovs are tagged splash bottles: fire where they break, no potion (GameThrowables). */
@Mixin(AbstractThrownPotion.class)
public abstract class AbstractThrownPotionMixin {
	@Inject(method = "onHit", at = @At("HEAD"), cancellable = true)
	private void gtasacraft$molotov(HitResult hit, CallbackInfo ci) {
		if (GameThrowables.potionLanded((AbstractThrownPotion) (Object) this, hit)) {
			ci.cancel();
		}
	}
}
