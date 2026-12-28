package dev.gtasacraft.mixin;

import dev.gtasacraft.world.SkyCollision;
import dev.gtasacraft.world.SkyTri;
import java.util.ArrayList;
import java.util.List;
import net.minecraft.world.entity.player.Player;
import net.minecraft.world.phys.AABB;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfoReturnable;

/**
 * Crouching stops at edges of both Minecraft's blocks and the game's ground. Minecraft finds an
 * edge with a block-collision query under the player; the player walks on the game's exact
 * triangles (TriCollider), which that query doesn't see, so on its own every step over the game's
 * ground looked like a drop. Ground counts here too: a walkable triangle under the shifted
 * footprint, from the fall depth below the feet up to a step above them, means no fall.
 */
@Mixin(Player.class)
public abstract class PlayerEdgeMixin {
	private static final double STEP_ABOVE = 0.6;

	@Inject(method = "canFallAtLeast", at = @At("RETURN"), cancellable = true)
	private void gtasacraft$groundIsGameToo(double dx, double dz, double depth, CallbackInfoReturnable<Boolean> cir) {
		Player self = (Player) (Object) this;
		if (!cir.getReturnValueZ() || !SkyCollision.usesSmoothCollider(self)) {
			return;
		}
		AABB box = self.getBoundingBox().move(dx, 0.0, dz);
		double feet = box.minY;
		List<SkyTri> tris = new ArrayList<>();
		SkyCollision.trianglesNear(new AABB(box.minX, feet - depth - 0.01, box.minZ, box.maxX, feet + STEP_ABOVE, box.maxZ), tris);
		for (SkyTri t : tris) {
			if (!t.walkable) {
				continue;
			}
			for (int i = 0; i <= 2; i++) {
				double x = box.minX + (box.maxX - box.minX) * i / 2.0;
				for (int k = 0; k <= 2; k++) {
					double h = t.heightAt(x, box.minZ + (box.maxZ - box.minZ) * k / 2.0);
					if (!Double.isNaN(h) && h >= feet - depth - 0.01 && h <= feet + STEP_ABOVE) {
						cir.setReturnValue(false);
						return;
					}
				}
			}
		}
	}
}
