package dev.gtasacraft.mixin;

import dev.gtasacraft.world.SkyMobSpawn;
import net.minecraft.core.BlockPos;
import net.minecraft.world.entity.EntityType;
import net.minecraft.world.entity.SpawnPlacementTypes;
import net.minecraft.world.entity.SpawnPlacements;
import net.minecraft.world.level.LevelReader;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfoReturnable;

/**
 * During a spawn attempt on the game's ground (SkyMobSpawn), that ground counts as the block a
 * monster spawns on: vanilla asks the block below, which is air there. See MobSpawnRulesMixin.
 */
@Mixin(SpawnPlacements.class)
public abstract class SpawnPlacementsMixin {
	@Inject(method = "isSpawnPositionOk", at = @At("RETURN"), cancellable = true)
	private static void gtasacraft$gameGround(EntityType<?> type, LevelReader level, BlockPos pos, CallbackInfoReturnable<Boolean> cir) {
		if (!cir.getReturnValueZ() && SkyMobSpawn.attempting() && SpawnPlacements.getPlacementType(type) == SpawnPlacementTypes.ON_GROUND
			&& level.getWorldBorder().isWithinBounds(pos) && SkyMobSpawn.standsOnGame(level, pos)) {
			cir.setReturnValue(true);
		}
	}
}
