package dev.gtasacraft.mixin;

import dev.gtasacraft.combat.GameArsenal;
import net.minecraft.world.entity.LivingEntity;
import net.minecraft.world.entity.projectile.Projectile;
import net.minecraft.world.entity.projectile.hurtingprojectile.LargeFireball;
import net.minecraft.world.item.ItemStack;
import net.minecraft.world.item.Items;
import net.minecraft.world.item.ProjectileWeaponItem;
import net.minecraft.world.level.Level;
import net.minecraft.world.phys.Vec3;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfoReturnable;

/**
 * The rocket launcher (GameArsenal) is a bow whose fire charge flies off as a ghast's fireball,
 * drawn and aimed like an arrow (the bow sets its speed and way). It blows up where it hits.
 */
@Mixin(ProjectileWeaponItem.class)
public abstract class ProjectileWeaponItemMixin {
	private static final int ROCKET_POWER = 2;  // explosion power (a ghast's is 1, TNT's 4)

	@Inject(method = "createProjectile", at = @At("HEAD"), cancellable = true)
	private void gtasacraft$rocket(Level level, LivingEntity shooter, ItemStack weapon, ItemStack ammo, boolean crit,
		CallbackInfoReturnable<Projectile> cir) {
		if (!ammo.is(Items.FIRE_CHARGE) || !GameArsenal.ROCKET_LAUNCHER.equals(GameArsenal.kitOf(weapon))) {
			return;
		}
		LargeFireball rocket = new LargeFireball(level, shooter, shooter.getLookAngle(), ROCKET_POWER);
		rocket.setPos(shooter.getX(), shooter.getEyeY() - 0.1, shooter.getZ());
		cir.setReturnValue(rocket);
	}
}
