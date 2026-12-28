package dev.gtasacraft.mixin;

import dev.gtasacraft.combat.GameThrowables;
import net.minecraft.world.entity.item.PrimedTnt;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfo;

/** Armed C4 doesn't burn down: its fuse is held until the detonator (GameThrowables). */
@Mixin(PrimedTnt.class)
public abstract class PrimedTntMixin {
	@Inject(method = "tick", at = @At("HEAD"))
	private void gtasacraft$holdC4(CallbackInfo ci) {
		PrimedTnt self = (PrimedTnt) (Object) this;
		if (GameThrowables.holdsFuse(self)) {
			self.setFuse(GameThrowables.heldFuse() + 1);  // the tick takes one off again
		}
	}
}
