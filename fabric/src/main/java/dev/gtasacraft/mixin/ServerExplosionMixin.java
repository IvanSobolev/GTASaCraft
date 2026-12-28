package dev.gtasacraft.mixin;

import com.llamalad7.mixinextras.injector.wrapoperation.Operation;
import com.llamalad7.mixinextras.injector.wrapoperation.WrapOperation;
import dev.gtasacraft.link.Proto;
import dev.gtasacraft.link.SkyLink;
import dev.gtasacraft.world.SkyDigBlast;
import java.util.List;
import java.util.Optional;
import net.minecraft.core.BlockPos;
import net.minecraft.world.level.BlockGetter;
import net.minecraft.world.level.Explosion;
import net.minecraft.world.level.ExplosionDamageCalculator;
import net.minecraft.world.level.ServerExplosion;
import net.minecraft.world.level.block.state.BlockState;
import net.minecraft.world.level.material.FluidState;
import org.jspecify.annotations.Nullable;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.Unique;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.ModifyVariable;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfoReturnable;

/**
 * Minecraft explosions in Skyrim's world: they blow Skyrim's ground and rock apart like blocks
 * (SkyDigBlast), and Skyrim feels them (loose objects are thrown and people knocked away).
 */
@Mixin(ServerExplosion.class)
public abstract class ServerExplosionMixin {
	@Unique
	private @Nullable SkyDigBlast gtasacraft$blast;

	@Inject(method = "explode", at = @At("HEAD"))
	private void gtasacraft$begin(CallbackInfoReturnable<Integer> cir) {
		this.gtasacraft$blast = SkyDigBlast.begin((ServerExplosion) (Object) this);
	}

	@WrapOperation(
		method = "calculateExplodedPositions",
		at = @At(
			value = "INVOKE",
			target = "Lnet/minecraft/world/level/ExplosionDamageCalculator;getBlockExplosionResistance(Lnet/minecraft/world/level/Explosion;Lnet/minecraft/world/level/BlockGetter;Lnet/minecraft/core/BlockPos;Lnet/minecraft/world/level/block/state/BlockState;Lnet/minecraft/world/level/material/FluidState;)Ljava/util/Optional;"
		)
	)
	private Optional<Float> gtasacraft$skyrimResists(
		ExplosionDamageCalculator calculator, Explosion explosion, BlockGetter level, BlockPos pos, BlockState block, FluidState fluid, Operation<Optional<Float>> original
	) {
		Optional<Float> vanilla = original.call(calculator, explosion, level, pos, block, fluid);
		return this.gtasacraft$blast != null ? this.gtasacraft$blast.resistance(pos, vanilla) : vanilla;
	}

	@ModifyVariable(method = "explode", at = @At("STORE"), ordinal = 0)
	private List<BlockPos> gtasacraft$skyrimBreaks(List<BlockPos> targets) {
		if (this.gtasacraft$blast != null) {
			ServerExplosion self = (ServerExplosion) (Object) this;
			this.gtasacraft$blast.materialize(targets, self.getBlockInteraction() != Explosion.BlockInteraction.KEEP
				&& self.getBlockInteraction() != Explosion.BlockInteraction.TRIGGER_BLOCK);
		}
		return targets;
	}

	@Inject(method = "explode", at = @At("RETURN"))
	private void gtasacraft$tellSkyrim(CallbackInfoReturnable<Integer> cir) {
		if (this.gtasacraft$blast != null) {
			this.gtasacraft$blast.finish();
			this.gtasacraft$blast = null;
		}
		if (!SkyLink.active() || dev.gtasacraft.combat.SkyCombat.gameBlast) {
			return; // the game's own blast (SkyCombat.gameExplosion) already went off there
		}
		ServerExplosion self = (ServerExplosion) (Object) this;
		var center = self.center();
		// Who set it off, so the game blames the right one (a creeper's blast isn't the player's crime).
		var cause = self.getIndirectSourceEntity();
		int monster = cause instanceof net.minecraft.world.entity.Mob mob ? mob.getId() : 0;
		int flags = cause instanceof net.minecraft.world.entity.player.Player ? Proto.EXPLOSION_BY_PLAYER : 0;
		SkyLink.pushEvent(Proto.EV_EXPLOSION, monster, (float) center.x, (float) center.y, (float) center.z, self.radius(), flags);
	}
}
