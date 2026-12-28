package dev.gtasacraft.mixin;

import com.llamalad7.mixinextras.injector.wrapoperation.Operation;
import com.llamalad7.mixinextras.injector.wrapoperation.WrapOperation;
import dev.gtasacraft.link.SkyLink;
import dev.gtasacraft.world.SkyPortals;
import net.minecraft.core.BlockPos;
import net.minecraft.server.level.ServerLevel;
import net.minecraft.tags.TagKey;
import net.minecraft.world.item.EnderEyeItem;
import net.minecraft.world.level.Level;
import net.minecraft.world.level.levelgen.structure.Structure;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;

/** In the game's world there are no strongholds: eyes of ender fly to the End's portal at Area 69. */
@Mixin(EnderEyeItem.class)
public abstract class EnderEyeItemMixin {
	@WrapOperation(
		method = "use",
		at = @At(value = "INVOKE", target = "Lnet/minecraft/server/level/ServerLevel;findNearestMapStructure(Lnet/minecraft/tags/TagKey;Lnet/minecraft/core/BlockPos;IZ)Lnet/minecraft/core/BlockPos;")
	)
	private BlockPos gtasacraft$toArea69(ServerLevel level, TagKey<Structure> tag, BlockPos from, int radius, boolean skipKnown, Operation<BlockPos> original) {
		if (level.dimension() == Level.OVERWORLD && SkyLink.active()) {
			return SkyPortals.eyeTarget(level, from);
		}
		return original.call(level, tag, from, radius, skipKnown);
	}
}
