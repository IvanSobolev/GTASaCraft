package dev.gtasacraft.world;

import static dev.gtasacraft.link.Proto.DIG_COBBLE;
import static dev.gtasacraft.link.Proto.TRI_DECK;
import static dev.gtasacraft.link.Proto.TRI_DIGGABLE;
import static dev.gtasacraft.link.Proto.TRI_MATERIAL_SHIFT;
import static dev.gtasacraft.link.Proto.TRI_TERRAIN;
import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertTrue;

import java.util.ArrayList;
import java.util.List;
import org.junit.jupiter.api.AfterEach;
import org.junit.jupiter.api.Test;

/** What's inside the game's geometry around bridges: a deck is a slab, not solid down to the road. */
class SkyDigProbeTest {
	private static final int COBBLE = TRI_DIGGABLE | DIG_COBBLE << TRI_MATERIAL_SHIFT;

	/** A flat square at height y over [-10, 10] in x and z, facing up or down. */
	private static void square(List<SkyTri> out, double y, boolean up, int flags) {
		float a = -10, b = 10, h = (float) y;
		if (up) {
			out.add(new SkyTri(new float[] { a, h, a, a, h, b, b, h, b }, 0, flags));
			out.add(new SkyTri(new float[] { a, h, a, b, h, b, b, h, a }, 0, flags));
		} else {
			out.add(new SkyTri(new float[] { a, h, a, b, h, b, a, h, b }, 0, flags));
			out.add(new SkyTri(new float[] { a, h, a, b, h, a, b, h, b }, 0, flags));
		}
	}

	private static int test(List<SkyTri> tris, double y) {
		SkyCollision.setTrianglesForTest(tris);
		return new SkyDig.Probe().around(0, y, 0, 1, y + 1, 1).test(0.5, y, 0.5);
	}

	@AfterEach
	void forget() {
		SkyCollision.setTrianglesForTest(List.of());
	}

	@Test
	void deckWithoutUndersideIsOnlyASlab() {
		List<SkyTri> tris = new ArrayList<>();
		square(tris, 3.0, true, COBBLE | TRI_TERRAIN); // the road under the bridge
		square(tris, 10.9, true, COBBLE | TRI_DECK);
		assertEquals(DIG_COBBLE, test(tris, 10.5));
		assertEquals(SkyDig.AIR, test(tris, 9.5)); // deeper than a deck: the open air under it
		assertEquals(SkyDig.AIR, test(tris, 5.5)); // far from every surface
	}

	@Test
	void deckIsSolidDownToItsUnderside() {
		List<SkyTri> tris = new ArrayList<>();
		square(tris, 3.0, true, COBBLE | TRI_TERRAIN);
		square(tris, 10.9, true, COBBLE | TRI_DECK);
		square(tris, 7.9, false, COBBLE);
		assertEquals(DIG_COBBLE, test(tris, 9.5));
		assertEquals(DIG_COBBLE, test(tris, 8.2));
		assertEquals(SkyDig.AIR, test(tris, 7.0));
	}

	@Test
	void landStopsAtAnUndersideUnderIt() {
		List<SkyTri> tris = new ArrayList<>();
		square(tris, 10.9, true, COBBLE | TRI_TERRAIN); // a high bridge: nothing found under it
		square(tris, 8.9, false, COBBLE);
		assertTrue(test(tris, 9.5) > SkyDig.AIR);
		assertEquals(SkyDig.AIR, test(tris, 7.0));
		assertEquals(SkyDig.AIR, test(tris, 3.0));
	}

	@Test
	void solidGroundStaysSolid() {
		List<SkyTri> tris = new ArrayList<>();
		square(tris, 10.9, true, COBBLE | TRI_TERRAIN);
		assertTrue(test(tris, 5.5) > SkyDig.AIR);
		square(tris, 3.0, true, COBBLE); // a floor far under the land (not an underside)
		assertTrue(test(tris, 5.5) > SkyDig.AIR);
	}
}
