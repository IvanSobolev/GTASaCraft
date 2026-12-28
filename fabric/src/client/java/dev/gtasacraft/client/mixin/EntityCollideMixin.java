package dev.gtasacraft.client.mixin;

import dev.gtasacraft.client.SkyClient;
import dev.gtasacraft.client.SkyCollider;
import net.minecraft.client.player.LocalPlayer;
import net.minecraft.world.entity.Entity;
import net.minecraft.world.phys.Vec3;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfoReturnable;

/**
 * After vanilla has collided the local player's movement with Minecraft blocks, collide it with
 * Skyrim's exact triangles (smooth slopes instead of voxel stair-steps).
 */
@Mixin(Entity.class)
public abstract class EntityCollideMixin {
	@Inject(method = "collide", at = @At("RETURN"), cancellable = true)
	private void gtasacraft$smoothSkyrimCollision(Vec3 movement, CallbackInfoReturnable<Vec3> cir) {
		if ((Object) this instanceof LocalPlayer player && SkyClient.linked() && !player.noPhysics) {
			Vec3 vanilla = cir.getReturnValue();
			Vec3 result = SkyCollider.collide(player, vanilla);
			SkyCollider.watchStuck(player, movement, vanilla, result);
			cir.setReturnValue(result);
		}
	}
}
