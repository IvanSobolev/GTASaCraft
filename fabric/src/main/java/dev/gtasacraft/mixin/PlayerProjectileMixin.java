package dev.gtasacraft.mixin;

import dev.gtasacraft.combat.GameArsenal;
import net.minecraft.world.entity.player.Player;
import net.minecraft.world.item.ItemStack;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfoReturnable;

/**
 * The game's launchers (GameArsenal) load their own ammo, not arrows: fire charges for the rocket
 * launcher, rockets for the heat-seeker, from the off hand first and then the inventory.
 */
@Mixin(Player.class)
public abstract class PlayerProjectileMixin {
	@Inject(method = "getProjectile", at = @At("HEAD"), cancellable = true)
	private void gtasacraft$launcherAmmo(ItemStack weapon, CallbackInfoReturnable<ItemStack> cir) {
		var ammo = GameArsenal.ammoFor(weapon);
		if (ammo == null) {
			return;
		}
		Player self = (Player) (Object) this;
		var inventory = self.getInventory();
		ItemStack offhand = self.getOffhandItem();
		if (offhand.is(ammo)) {
			cir.setReturnValue(offhand);
			return;
		}
		for (int i = 0; i < inventory.getContainerSize(); i++) {
			ItemStack stack = inventory.getItem(i);
			if (stack.is(ammo)) {
				cir.setReturnValue(stack);
				return;
			}
		}
		cir.setReturnValue(self.hasInfiniteMaterials() ? new ItemStack(ammo) : ItemStack.EMPTY);
	}
}
