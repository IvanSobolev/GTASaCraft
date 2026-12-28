package dev.gtasacraft.mixin;

import com.llamalad7.mixinextras.injector.wrapoperation.Operation;
import com.llamalad7.mixinextras.injector.wrapoperation.WrapOperation;
import dev.gtasacraft.world.SkyMobSpawn;
import net.minecraft.core.BlockPos;
import net.minecraft.server.level.ServerLevel;
import net.minecraft.util.RandomSource;
import net.minecraft.world.entity.Entity;
import net.minecraft.world.entity.MobCategory;
import net.minecraft.world.level.Level;
import net.minecraft.world.level.NaturalSpawner;
import net.minecraft.world.level.chunk.LevelChunk;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.ModifyArg;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfo;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfoReturnable;

/**
 * Vanilla picks each attempt's height between the bottom of the world and the column's top block;
 * the mirror world is 2048 tall with its bottom at -1024, so nearly all of them were in the void
 * under a farm. They start 64 blocks under the chunk's lowest blocks instead, as in a vanilla world
 * (unchanged there: its bedrock is at the bottom).
 * Now and then one of vanilla's monster spawn attempts goes to the game's ground (SkyMobSpawn):
 * its random position in the chunk is moved onto the game's ground, and its pack is kept small.
 */
@Mixin(NaturalSpawner.class)
public abstract class NaturalSpawnerMixin {
	@Inject(method = "spawnCategoryForChunk", at = @At("HEAD"))
	private static void gtasacraft$begin(MobCategory category, ServerLevel level, LevelChunk chunk, NaturalSpawner.SpawnPredicate predicate,
		NaturalSpawner.AfterSpawnCallback callback, CallbackInfo ci) {
		SkyMobSpawn.beginAttempt(category);
	}

	@Inject(method = "spawnCategoryForChunk", at = @At("RETURN"))
	private static void gtasacraft$end(MobCategory category, ServerLevel level, LevelChunk chunk, NaturalSpawner.SpawnPredicate predicate,
		NaturalSpawner.AfterSpawnCallback callback, CallbackInfo ci) {
		SkyMobSpawn.endAttempt();
	}

	@WrapOperation(
		method = "getRandomPosWithin",
		at = @At(value = "INVOKE", target = "Lnet/minecraft/util/Mth;randomBetweenInclusive(Lnet/minecraft/util/RandomSource;II)I")
	)
	private static int gtasacraft$floorUnderBlocks(RandomSource random, int min, int max, Operation<Integer> original, Level level, LevelChunk chunk) {
		// An empty column of a chunk with blocks elsewhere tops out at the bottom: vanilla's range then.
		return original.call(random, Math.min(SkyMobSpawn.searchFloor(chunk, min), max), max);
	}

	@Inject(method = "getRandomPosWithin", at = @At("RETURN"), cancellable = true)
	private static void gtasacraft$onGameGround(Level level, LevelChunk chunk, CallbackInfoReturnable<BlockPos> cir) {
		if (level instanceof ServerLevel server) {
			BlockPos pos = SkyMobSpawn.pick(server, chunk);
			if (pos != null) {
				cir.setReturnValue(pos);
			}
		}
	}

	@Inject(method = "isValidSpawnPostitionForType", at = @At("HEAD"), cancellable = true)
	private static void gtasacraft$smallPack(CallbackInfoReturnable<Boolean> cir) {
		if (SkyMobSpawn.packFull()) {
			cir.setReturnValue(false);
		}
	}

	@ModifyArg(
		method = "spawnCategoryForPosition(Lnet/minecraft/world/entity/MobCategory;Lnet/minecraft/server/level/ServerLevel;Lnet/minecraft/world/level/chunk/ChunkAccess;Lnet/minecraft/core/BlockPos;Lnet/minecraft/world/level/NaturalSpawner$SpawnPredicate;Lnet/minecraft/world/level/NaturalSpawner$AfterSpawnCallback;)V",
		at = @At(value = "INVOKE", target = "Lnet/minecraft/server/level/ServerLevel;addFreshEntityWithPassengers(Lnet/minecraft/world/entity/Entity;)V")
	)
	private static Entity gtasacraft$counted(Entity mob) {
		SkyMobSpawn.spawned(mob);
		return mob;
	}
}
