package dev.gtasacraft.client;

import dev.gtasacraft.combat.SkyCombat;
import dev.gtasacraft.link.Proto;
import dev.gtasacraft.link.SkyLink;
import net.minecraft.client.Minecraft;
import net.minecraft.client.gui.screens.PauseScreen;
import net.minecraft.server.level.ServerPlayer;
import net.minecraft.client.input.KeyEvent;
import net.minecraft.client.input.MouseButtonInfo;
import org.lwjgl.sdl.SDLKeyboard;

/**
 * Replays Skyrim-captured input into Minecraft's own input handlers, as if the (hidden) MC
 * window had focus. Keeps a virtual keyboard so InputConstants.isKeyDown() still works.
 */
public final class InputBridge {
	private static final boolean[] KEYS = new boolean[512];
	private static final boolean[] BUTTONS = new boolean[8];
	private static double cursorX, cursorY;
	private static int modifiers;
	private static int clickLogs;

	private InputBridge() {
	}

	public static boolean isKeyDown(int scancode) {
		return scancode >= 0 && scancode < KEYS.length && KEYS[scancode];
	}

	public static void drain(Minecraft minecraft) {
		SkyLink.drainInput((type, code, a, b, c) -> dispatch(minecraft, type, code, a, b, c));
	}

	private static void dispatch(Minecraft minecraft, int type, int code, int a, int b, int c) {
		long handle = minecraft.getWindow().handle();
		switch (type) {
			case Proto.IN_KEY -> key(minecraft, handle, code, a != 0);
			case Proto.IN_MOUSE_BUTTON -> {
				if (code > 0 && code < BUTTONS.length) {
					BUTTONS[code] = a != 0;
				}
				if (a != 0 && clickLogs++ < 20) {
					var hit = minecraft.hitResult;
					dev.gtasacraft.GTASaCraft.LOG.info("GTASaCraft: click {} -> {} {} (grabbed {}, screen {})", code, hit == null ? "null" : hit.getType(),
						hit instanceof net.minecraft.world.phys.EntityHitResult eh ? eh.getEntity().getName().getString() : hit == null ? "" : hit.getLocation(),
						minecraft.mouseHandler.isMouseGrabbed(), minecraft.gui.screen());
				}
				minecraft.mouseHandler.onButton(handle, new MouseButtonInfo(code, modifiers), a != 0 ? 1 : 0);
			}
			case Proto.IN_SCROLL -> minecraft.mouseHandler.onScroll(handle, 0.0, a / 120.0);
			case Proto.IN_CURSOR -> {
				double dx = a - cursorX;
				double dy = b - cursorY;
				cursorX = a;
				cursorY = b;
				minecraft.mouseHandler.onMove(handle, a, b, dx, dy);
			}
			case Proto.IN_TEXT -> {
				if (minecraft.gui.screen() != null) {
					minecraft.keyboardHandler.textInput(handle, new String(Character.toChars(a)));
				}
			}
			case Proto.IN_RELEASE_ALL -> releaseAll();
			case Proto.IN_HURT -> hurt(minecraft, code, a / 100.0F, b, c);
			case Proto.IN_HURT_MOB -> hurtMob(minecraft, a, b / 100.0F, c);
			case Proto.IN_PUSH -> {
				var server = minecraft.getSingleplayerServer();
				if (server != null && minecraft.player != null) {
					var uuid = minecraft.player.getUUID();
					server.execute(() -> SkyCombat.push(server, uuid, a, b / 1000.0, code / 1000.0, c / 1000.0));
				}
			}
			case Proto.IN_IGNITE -> {
				var server = minecraft.getSingleplayerServer();
				if (server != null && minecraft.player != null) {
					var uuid = minecraft.player.getUUID();
					server.execute(() -> SkyCombat.ignite(server, uuid, a, b, code != 0));
				}
			}
			case Proto.IN_EXPLODE -> {
				var server = minecraft.getSingleplayerServer();
				if (server != null && minecraft.player != null) {
					var uuid = minecraft.player.getUUID();
					server.execute(() -> SkyCombat.gameExplosion(server, uuid, a / 100.0, b / 100.0, c / 100.0, code / 100.0F));
				}
			}
			case Proto.IN_GAME_WEAPON -> gameWeapon(minecraft, code, a);
			case Proto.IN_GROUND -> dev.gtasacraft.world.SkyPortals.onGround(a, b, c);
			case Proto.IN_ENTER_PORTAL -> {
				var server = minecraft.getSingleplayerServer();
				if (server != null && minecraft.player != null) {
					var uuid = minecraft.player.getUUID();
					var pos = new net.minecraft.core.BlockPos(a, b, c);
					server.execute(() -> dev.gtasacraft.world.SkyPortals.enterWithVehicle(server, uuid, pos, code));
				}
			}
			case Proto.IN_TRAIN_BREAK, Proto.IN_RESTORE_GROUND -> {
				var server = minecraft.getSingleplayerServer();
				if (server != null && minecraft.player != null) {
					var uuid = minecraft.player.getUUID();
					var pos = new net.minecraft.core.BlockPos(a, b, c);
					if (type == Proto.IN_TRAIN_BREAK) {
						server.execute(() -> dev.gtasacraft.world.SkyTrains.trainBreak(server, uuid, pos));
					} else {
						server.execute(() -> dev.gtasacraft.world.SkyTrains.restore(server, uuid, pos, code));
					}
				}
			}
			case Proto.IN_OPEN_MENU -> {
				if (minecraft.gui.screen() == null && minecraft.player != null) {
					releaseAll();
					minecraft.gui.setScreen(new PauseScreen(true));
				}
			}
			default -> {
			}
		}
	}

	/**
	 * The game hurt a monster's stand-in: the monster takes it as Minecraft damage from that actor's
	 * stand-in, so it turns on whoever hit it. Only in our own world (the server is ours).
	 */
	private static void hurtMob(Minecraft minecraft, int entityId, float gameDamage, int attackerActor) {
		var server = minecraft.getSingleplayerServer();
		if (server == null || minecraft.player == null || gameDamage <= 0.0F) {
			return;
		}
		var uuid = minecraft.player.getUUID();
		server.execute(() -> SkyCombat.hurtMob(server, uuid, entityId, gameDamage, attackerActor));
	}

	/** The game's player picked up a weapon: its Minecraft counterpart, from our server or the host's. */
	private static void gameWeapon(Minecraft minecraft, int weapon, int amount) {
		var server = minecraft.getSingleplayerServer();
		if (minecraft.player == null) {
			return;
		}
		if (server == null) {
			if (net.fabricmc.fabric.api.client.networking.v1.ClientPlayNetworking.canSend(dev.gtasacraft.net.SkyNet.GameWeapon.TYPE)) {
				net.fabricmc.fabric.api.client.networking.v1.ClientPlayNetworking.send(new dev.gtasacraft.net.SkyNet.GameWeapon(weapon, amount));
			}
			return;
		}
		var uuid = minecraft.player.getUUID();
		server.execute(() -> {
			ServerPlayer player = server.getPlayerList().getPlayer(uuid);
			if (player != null) {
				dev.gtasacraft.combat.GameArsenal.give(player, weapon, amount);
			}
		});
	}

	/** Skyrim hit the player: apply it as Minecraft damage on the integrated server (or the host's). */
	private static void hurt(Minecraft minecraft, int kind, float skyrimDamage, int attacker, int flags) {
		var server = minecraft.getSingleplayerServer();
		if (minecraft.player == null) {
			return;
		}
		if (server == null) {
			// A guest in a friend's world: the host's server applies it.
			if (net.fabricmc.fabric.api.client.networking.v1.ClientPlayNetworking.canSend(dev.gtasacraft.net.SkyNet.Hurt.TYPE)) {
				net.fabricmc.fabric.api.client.networking.v1.ClientPlayNetworking.send(new dev.gtasacraft.net.SkyNet.Hurt(kind, skyrimDamage, attacker, flags));
			}
			return;
		}
		var uuid = minecraft.player.getUUID();
		server.execute(() -> {
			ServerPlayer player = server.getPlayerList().getPlayer(uuid);
			if (player != null) {
				SkyCombat.hurtPlayer(player, kind, skyrimDamage, attacker, flags);
			}
		});
	}

	private static void key(Minecraft minecraft, long handle, int scancode, boolean down) {
		if (scancode <= 0 || scancode >= KEYS.length) {
			return;
		}
		boolean wasDown = KEYS[scancode];
		KEYS[scancode] = down;
		updateModifiers();
		int action = down ? (wasDown ? -1 : 1) : 0; // -1 = repeat
		int keycode = SDLKeyboard.SDL_GetKeyFromScancode(scancode, (short) modifiers, true);
		minecraft.keyboardHandler.keyPress(handle, action, new KeyEvent(scancode, keycode, modifiers));
	}

	private static void updateModifiers() {
		int m = 0;
		if (KEYS[225]) m |= 0x0001; // SDL_KMOD_LSHIFT
		if (KEYS[229]) m |= 0x0002; // SDL_KMOD_RSHIFT
		if (KEYS[224]) m |= 0x0040; // SDL_KMOD_LCTRL
		if (KEYS[228]) m |= 0x0080; // SDL_KMOD_RCTRL
		if (KEYS[226]) m |= 0x0100; // SDL_KMOD_LALT
		if (KEYS[230]) m |= 0x0200; // SDL_KMOD_RALT
		modifiers = m;
	}

	/** Lift every key and button we think is held (focus moved to Skyrim, link dropped, ...). */
	public static void releaseAll() {
		Minecraft minecraft = Minecraft.getInstance();
		long handle = minecraft.getWindow().handle();
		for (int sc = 0; sc < KEYS.length; sc++) {
			if (KEYS[sc]) {
				KEYS[sc] = false;
				updateModifiers();
				minecraft.keyboardHandler.keyPress(handle, 0, new KeyEvent(sc, SDLKeyboard.SDL_GetKeyFromScancode(sc, (short) 0, true), modifiers));
			}
		}
		for (int button = 1; button < BUTTONS.length; button++) {
			if (BUTTONS[button]) {
				BUTTONS[button] = false;
				minecraft.mouseHandler.onButton(handle, new MouseButtonInfo(button, 0), 0);
			}
		}
	}
}
