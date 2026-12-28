package dev.gtasacraft.mixin;

import dev.gtasacraft.world.SkyMobSpawn;
import net.minecraft.core.BlockPos;
import net.minecraft.util.RandomSource;
import net.minecraft.world.entity.EntitySpawnReason;
import net.minecraft.world.entity.EntityType;
import net.minecraft.world.entity.Mob;
import net.minecraft.world.level.LevelAccessor;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfoReturnable;

/**
 * The second half of SpawnPlacementsMixin: a monster's own spawn rule also asks for a block below
 * (after vanilla's light and difficulty checks, which still apply).
 */
@Mixin(Mob.class)
public abstract class MobSpawnRulesMixin {
	@Inject(method = "checkMobSpawnRules", at = @At("RETURN"), cancellable = true)
	private static void gtasacraft$gameGround(EntityType<? extends Mob> type, LevelAccessor level, EntitySpawnReason reason, BlockPos pos, RandomSource random,
		CallbackInfoReturnable<Boolean> cir) {
		if (!cir.getReturnValueZ() && SkyMobSpawn.attempting() && reason == EntitySpawnReason.NATURAL && SkyMobSpawn.standsOnGame(level, pos)) {
			cir.setReturnValue(true);
		}
	}
}
