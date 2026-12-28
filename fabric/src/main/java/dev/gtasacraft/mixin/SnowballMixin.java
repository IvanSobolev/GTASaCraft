package dev.gtasacraft.mixin;

import dev.gtasacraft.combat.GameThrowables;
import net.minecraft.world.entity.projectile.throwableitemprojectile.Snowball;
import net.minecraft.world.phys.HitResult;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfo;

/** The game's grenades and C4 charges are tagged snowballs: they land as TNT (GameThrowables). */
@Mixin(Snowball.class)
public abstract class SnowballMixin {
	@Inject(method = "onHit", at = @At("HEAD"), cancellable = true)
	private void gtasacraft$gameThrowable(HitResult hit, CallbackInfo ci) {
		if (GameThrowables.snowballLanded((Snowball) (Object) this, hit)) {
			ci.cancel();
		}
	}
}
