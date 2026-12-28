package dev.gtasacraft.client;

import dev.gtasacraft.GTASaCraft;
import dev.gtasacraft.link.SkyLink;
import net.fabricmc.fabric.api.client.rendering.v1.hud.HudElementRegistry;
import net.fabricmc.fabric.api.client.rendering.v1.hud.VanillaHudElements;
import net.minecraft.client.Minecraft;
import net.minecraft.client.gui.Font;
import net.minecraft.client.gui.GuiGraphicsExtractor;
import net.minecraft.resources.Identifier;

/**
 * GTA's money and wanted stars in Minecraft's HUD, in GTA's corner (top right, under Minecraft's
 * effect icons). Shown only when the game sends them (kSkyCrimeHud: GtaCraft; Skyrim never does).
 * Also hides the crosshair while the game shows its own camera (kSkyHudOnly: CJ in a vehicle).
 */
public final class CrimeHud {
	private static final int MAX_STARS = 6;
	private static final int MONEY_COLOR = 0xFF36A845; // GTA's money green
	private static final int STAR_COLOR = 0xFFFFC733;
	private static final int NO_STAR_COLOR = 0x90000000;
	private static final float MONEY_SCALE = 1.5F;
	private static final float STAR_SCALE = 1.25F;

	private CrimeHud() {
	}

	public static void register() {
		HudElementRegistry.attachElementAfter(VanillaHudElements.MOB_EFFECTS, Identifier.fromNamespaceAndPath(GTASaCraft.MOD_ID, "crime"), CrimeHud::extract);
		HudElementRegistry.replaceElement(VanillaHudElements.CROSSHAIR, crosshair -> (graphics, delta) -> {
			if (!SkyClient.linked() || !SkyClient.sky().hudOnly()) {
				crosshair.extractRenderState(graphics, delta);
			}
		});
	}

	private static void extract(GuiGraphicsExtractor graphics, net.minecraft.client.DeltaTracker delta) {
		SkyLink.SkyState sky = SkyClient.sky();
		Minecraft minecraft = Minecraft.getInstance();
		if (!SkyClient.linked() || !sky.crimeHud() || minecraft.player == null) {
			return;
		}
		Font font = minecraft.font;
		int right = graphics.guiWidth() - 4;
		// Minecraft's effect icons take the top right corner: two rows of 26 when both kinds are active.
		var effects = minecraft.player.getActiveEffects();
		int y = 4;
		if (!effects.isEmpty()) {
			boolean harmful = effects.stream().anyMatch(e -> !e.getEffect().value().isBeneficial());
			boolean beneficial = effects.stream().anyMatch(e -> e.getEffect().value().isBeneficial());
			y += harmful && beneficial ? 52 : 26;
		}

		String money = (sky.money < 0 ? "-$" : "$") + String.format("%08d", Math.abs((long) sky.money));
		drawScaled(graphics, font, money, right, y, MONEY_SCALE, MONEY_COLOR);
		y += Math.round(font.lineHeight * MONEY_SCALE) + 2;

		// GTA shows all six, the empty ones faint, only while wanted.
		int wanted = Math.clamp(sky.wantedLevel, 0, MAX_STARS);
		if (wanted == 0) {
			return;
		}
		float starW = font.width("★") * STAR_SCALE + 1;
		for (int i = 0; i < MAX_STARS; i++) {
			// The first star is the rightmost, like GTA's.
			int x = Math.round(right - i * starW);
			drawScaled(graphics, font, "★", x, y, STAR_SCALE, i < wanted ? STAR_COLOR : NO_STAR_COLOR);
		}
	}

	/** Text right-aligned at {@code right}, top at {@code y}, scaled about that corner. */
	private static void drawScaled(GuiGraphicsExtractor graphics, Font font, String text, int right, int y, float scale, int color) {
		var pose = graphics.pose();
		pose.pushMatrix();
		pose.translate(right, y);
		pose.scale(scale, scale);
		graphics.text(font, text, -font.width(text), 0, color, true);
		pose.popMatrix();
	}
}
