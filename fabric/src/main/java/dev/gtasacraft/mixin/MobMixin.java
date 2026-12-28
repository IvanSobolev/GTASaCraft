package dev.gtasacraft.mixin;

import dev.gtasacraft.combat.SkyrimActorEntity;
import net.minecraft.world.entity.EntityType;
import net.minecraft.world.entity.Mob;
import net.minecraft.world.entity.NeutralMob;
import net.minecraft.world.entity.ai.goal.GoalSelector;
import net.minecraft.world.entity.ai.goal.target.NearestAttackableTargetGoal;
import net.minecraft.world.entity.monster.Monster;
import net.minecraft.world.level.Level;
import org.spongepowered.asm.mixin.Final;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.Shadow;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfo;

/**
 * Monsters go after the game's people (their stand-ins, SkyrimActorEntity) the way they go after
 * players, with vanilla's own targeting goal: zombies and skeletons attack them, creepers walk up
 * and blow up next to them. Players come first (vanilla's player goals have higher priority);
 * neutral monsters (endermen, zombified piglins) stay neutral.
 */
@Mixin(Mob.class)
public abstract class MobMixin {
	@Shadow
	@Final
	protected GoalSelector targetSelector;

	@Inject(method = "<init>", at = @At("TAIL"))
	private void gtasacraft$targetPeople(EntityType<? extends Mob> type, Level level, CallbackInfo ci) {
		Mob self = (Mob) (Object) this;
		if (level.isClientSide() || !(self instanceof Monster) || self instanceof NeutralMob) {
			return;
		}
		this.targetSelector.addGoal(
			3, new NearestAttackableTargetGoal<>(self, SkyrimActorEntity.class, true, (target, serverLevel) -> ((SkyrimActorEntity) target).isMonsterTarget())
		);
	}
}
