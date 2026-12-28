package dev.gtasacraft.mixin;

import com.llamalad7.mixinextras.injector.wrapoperation.Operation;
import com.llamalad7.mixinextras.injector.wrapoperation.WrapOperation;
import dev.gtasacraft.world.SkyCollision;
import net.minecraft.core.BlockPos;
import net.minecraft.world.level.BlockCollisions;
import net.minecraft.world.level.CollisionGetter;
import net.minecraft.world.level.block.state.BlockState;
import net.minecraft.world.phys.shapes.CollisionContext;
import net.minecraft.world.phys.shapes.EntityCollisionContext;
import net.minecraft.world.phys.shapes.Shapes;
import net.minecraft.world.phys.shapes.VoxelShape;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;

/**
 * Adds Skyrim's geometry to every block-collision query. Vanilla movement, step-up, onGround
 * and fall-damage logic then run unchanged against it.
 */
@Mixin(BlockCollisions.class)
public abstract class BlockCollisionsMixin {
	@WrapOperation(
		method = "computeNext",
		at = @At(
			value = "INVOKE",
			target = "Lnet/minecraft/world/phys/shapes/CollisionContext;getCollisionShape(Lnet/minecraft/world/level/block/state/BlockState;Lnet/minecraft/world/level/CollisionGetter;Lnet/minecraft/core/BlockPos;)Lnet/minecraft/world/phys/shapes/VoxelShape;"
		)
	)
	private VoxelShape gtasacraft$addSkyrimShape(
		CollisionContext context, BlockState state, CollisionGetter level, BlockPos pos, Operation<VoxelShape> original
	) {
		VoxelShape blockShape = original.call(context, state, level, pos);
		// The walls of holes dug into Skyrim's ground: solid for everyone, except for whoever walks on the
		// game's exact triangles (the player) on the ground beside a hole: their feet stand at the wall's
		// top, and Minecraft's own pass, which runs first and lets gravity take them a little under it
		// each tick, would find the wall beside them in every cell next to a hole (a ledge you walk into
		// but can jump onto). Over the hole itself (falling in, or standing on its floor) the walls stay,
		// or they'd slip into them: that's the cell the feet are in being dug, not the wall's own cell
		// (under a hole the floor's own cell is never dug, and the player fell through it).
		if (state.isAir()) {
			VoxelShape wall = dev.gtasacraft.world.SkyDig.wallShape(level, pos);
			if (wall != null && context instanceof EntityCollisionContext walker && walker.getEntity() != null) {
				var entity = walker.getEntity();
				if (SkyCollision.usesSmoothCollider(entity) && entity.getY() >= pos.getY() + wall.max(net.minecraft.core.Direction.Axis.Y) - 0.01
					&& !dev.gtasacraft.world.SkyDig.dugAt(level, net.minecraft.util.Mth.floor(entity.getX()), net.minecraft.util.Mth.floor(entity.getY() + 1.0E-4),
						net.minecraft.util.Mth.floor(entity.getZ()))) {
					wall = null;
				}
			}
			if (wall != null) {
				blockShape = blockShape.isEmpty() ? wall : Shapes.or(blockShape, wall);
			}
		}
		if (context instanceof EntityCollisionContext entityContext && SkyCollision.usesSmoothCollider(entityContext.getEntity())) {
			return blockShape; // this entity collides with Skyrim's exact triangles instead (SkyCollider)
		}
		VoxelShape sky = SkyCollision.shapeAt(pos);
		if (sky == null) {
			return blockShape;
		}
		return blockShape.isEmpty() ? sky : Shapes.or(blockShape, sky);
	}
}
