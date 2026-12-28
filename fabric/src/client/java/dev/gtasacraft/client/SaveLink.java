package dev.gtasacraft.client;

import dev.gtasacraft.GTASaCraft;
import dev.gtasacraft.link.SkyLink;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.util.Comparator;
import java.util.Properties;
import java.util.stream.Stream;
import net.minecraft.client.Minecraft;
import net.minecraft.client.server.IntegratedServer;
import net.minecraft.world.level.storage.LevelResource;
import org.jspecify.annotations.Nullable;

/**
 * The mirror world goes with the game's saves (GTA, SkyState's save fields): when the game saves,
 * the world is copied as that save slot's; when the game loads a save, the world is put back as it
 * was then (blocks broken since come back, along with the inventory and everything else), and a
 * new game starts a fresh world. Copies live in {@code gtasacraft_saves/slot<N>} next to
 * {@code saves/}. {@code linkSaves=false} in config/gtasacraft.properties turns this off.
 */
public final class SaveLink {
	private static final String LOCK = "session.lock";
	private static boolean started;
	private static boolean enabled;
	private static Path dir;
	// The last tokens handled (kept across runs, so a Minecraft restart doesn't do them again).
	private static int doneLoad, doneSave;
	// A loaded save's world to put back once the world is closed: its slot (0: a fresh world).
	private static @Nullable Integer pendingRestore;
	private static @Nullable IntegratedServer closing;
	private static int restoreTries;
	private static boolean movedAway;  // the old world is in _previous already

	private SaveLink() {
	}

	/** Every frame while linked, before {@link MirrorWorld#openWhenReady}. */
	public static void frame(Minecraft minecraft, SkyLink.SkyState sky) {
		if (!started) {
			start(minecraft);
		}
		if (!enabled) {
			doneLoad = sky.loadToken;  // nothing to put back: the game needn't wait for us
			return;
		}
		if (sky.loadToken != 0 && sky.loadToken != doneLoad) {
			doneLoad = sky.loadToken;
			writeState();
			loaded(minecraft, sky.loadSlot);
		}
		if (sky.saveToken != 0 && sky.saveToken != doneSave && pendingRestore == null) {
			if (MirrorWorld.friendAddress(minecraft) != null) {
				doneSave = sky.saveToken;  // a friend's world isn't ours to keep
				writeState();
				return;
			}
			IntegratedServer server = minecraft.getSingleplayerServer();
			if (server == null || minecraft.level == null || minecraft.player == null) {
				return;  // the world is still opening: once it's there
			}
			doneSave = sky.saveToken;
			writeState();
			int slot = sky.saveSlot;
			server.execute(() -> snapshot(server, slot));
		}
	}

	/** McState.loadAck: the game's last load whose world is open here (the game waits for it). */
	public static int loadAck(Minecraft minecraft) {
		return pendingRestore == null && minecraft.level != null && minecraft.player != null ? doneLoad : 0;
	}

	/** The game loaded a save (slot 0: started a new game). */
	private static void loaded(Minecraft minecraft, int slot) {
		if (MirrorWorld.friendAddress(minecraft) != null) {
			GTASaCraft.LOG.info("GTASaCraft: the game loaded save {}, but we're in a friend's world: it stays as it is", slot);
			return;
		}
		if (slot > 0 && !Files.isDirectory(slotDir(slot))) {
			GTASaCraft.LOG.info("GTASaCraft: the game loaded save {}; no world was kept with it, so the world stays as it is", slot);
			MirrorWorld.note("This GTA save has no Minecraft world kept with it yet: the world stays as it is (it's kept from your next save).");
			return;
		}
		GTASaCraft.LOG.info("GTASaCraft: the game loaded {}: {}", slot > 0 ? "save " + slot : "a new game", slot > 0 ? "putting back the world kept with it" : "starting a fresh world");
		pendingRestore = slot;
		restoreTries = 0;
		movedAway = false;
		closing = minecraft.getSingleplayerServer();
		if (minecraft.level != null || closing != null) {
			MirrorWorld.reopen(minecraft);
		}
	}

	/**
	 * Before the mirror world opens: puts back the world of the save the game loaded. False while
	 * the old world is still closing (its server saving and letting go of the files).
	 */
	public static boolean beforeOpen(Minecraft minecraft) {
		Integer slot = pendingRestore;
		if (slot == null) {
			return true;
		}
		if (minecraft.getSingleplayerServer() != null || (closing != null && !closing.isStopped())) {
			return false;
		}
		closing = null;
		Path world = minecraft.getLevelSource().getLevelPath(GTASaCraft.WORLD_NAME);
		try {
			// The world as it was goes to _previous (one step back, in case a load was a mistake).
			Path previous = dir.resolve("_previous");
			if (!movedAway) {
				deleteTree(previous);
				if (Files.exists(world)) {
					Files.move(world, previous);
				}
				movedAway = true;
			} else {
				deleteTree(world);  // a copy that failed half way
			}
			if (slot > 0) {
				copyTree(slotDir(slot), world);
				MirrorWorld.note("Minecraft world put back as it was at this GTA save.");
			} else {
				MirrorWorld.note("New GTA game: a fresh Minecraft world (the old one is in gtasacraft_saves/_previous).");
			}
			GTASaCraft.LOG.info("GTASaCraft: world {} (the old one is in {})", slot > 0 ? "put back from save " + slot : "cleared for a new game", previous);
		} catch (IOException e) {
			// Windows may still hold a file of the closing world for a moment: try again.
			if (++restoreTries < 200) {
				if (restoreTries % 20 == 1) {
					GTASaCraft.LOG.warn("GTASaCraft: couldn't swap the world yet ({}); retrying", e.toString());
				}
				return false;
			}
			GTASaCraft.LOG.error("GTASaCraft: couldn't put back the world of save {}", slot, e);
			MirrorWorld.note("Couldn't put back the Minecraft world of this GTA save (see the log).");
		}
		pendingRestore = null;
		return true;
	}

	/** On the server thread: everything written out, then the world copied as the slot's. */
	private static void snapshot(IntegratedServer server, int slot) {
		long started = System.currentTimeMillis();
		try {
			server.saveEverything(true, true, true);
			Path world = server.getWorldPath(LevelResource.ROOT).toAbsolutePath().normalize();
			Path target = slotDir(slot);
			Path temp = dir.resolve("slot" + slot + ".tmp");
			deleteTree(temp);
			copyTree(world, temp);
			deleteTree(target);
			Files.move(temp, target, StandardCopyOption.ATOMIC_MOVE);
			GTASaCraft.LOG.info("GTASaCraft: world kept as save {}'s ({} ms)", slot, System.currentTimeMillis() - started);
		} catch (IOException | RuntimeException e) {
			GTASaCraft.LOG.error("GTASaCraft: couldn't keep the world as save {}'s", slot, e);
			Minecraft.getInstance().execute(() -> MirrorWorld.note("Couldn't keep the Minecraft world with this GTA save (see the log)."));
		}
	}

	private static Path slotDir(int slot) {
		return dir.resolve("slot" + slot);
	}

	private static void start(Minecraft minecraft) {
		started = true;
		Path game = minecraft.gameDirectory.toPath();
		dir = game.resolve("gtasacraft_saves");
		Properties config = new Properties();
		try (var in = Files.newBufferedReader(game.resolve("config").resolve("gtasacraft.properties"))) {
			config.load(in);
		} catch (IOException e) {
			// none yet: the defaults
		}
		enabled = !"false".equalsIgnoreCase(config.getProperty("linkSaves", "true").trim());
		Properties state = new Properties();
		try (var in = Files.newBufferedReader(dir.resolve("state.properties"))) {
			state.load(in);
			doneLoad = Integer.parseUnsignedInt(state.getProperty("load", "0"));
			doneSave = Integer.parseUnsignedInt(state.getProperty("save", "0"));
		} catch (IOException | NumberFormatException e) {
			// first run
		}
		GTASaCraft.LOG.info("GTASaCraft: world {} with the game's saves ({})", enabled ? "goes" : "doesn't go (linkSaves=false)", dir);
	}

	private static void writeState() {
		try {
			Files.createDirectories(dir);
			Files.writeString(dir.resolve("state.properties"),
				"# GTASaCraft: the last game save/load the world followed\nload=" + Integer.toUnsignedString(doneLoad) + "\nsave=" + Integer.toUnsignedString(doneSave) + "\n");
		} catch (IOException e) {
			GTASaCraft.LOG.warn("GTASaCraft: couldn't write {}", dir.resolve("state.properties"), e);
		}
	}

	private static void copyTree(Path from, Path to) throws IOException {
		try (Stream<Path> paths = Files.walk(from)) {
			for (Path p : (Iterable<Path>) paths::iterator) {
				if (p.getFileName() != null && p.getFileName().toString().equals(LOCK)) {
					continue;
				}
				Path q = to.resolve(from.relativize(p).toString());
				if (Files.isDirectory(p)) {
					Files.createDirectories(q);
				} else {
					Files.copy(p, q, StandardCopyOption.REPLACE_EXISTING);
				}
			}
		}
	}

	private static void deleteTree(Path root) throws IOException {
		if (!Files.exists(root)) {
			return;
		}
		try (Stream<Path> paths = Files.walk(root)) {
			for (Path p : (Iterable<Path>) paths.sorted(Comparator.reverseOrder())::iterator) {
				Files.delete(p);
			}
		}
	}
}
