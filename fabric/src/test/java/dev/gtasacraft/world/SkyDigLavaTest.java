package dev.gtasacraft.world;

import static dev.gtasacraft.link.Proto.DIG_CAVE;
import static dev.gtasacraft.link.Proto.DIG_LAVA;
import static dev.gtasacraft.link.Proto.DIG_NONE;
import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertTrue;

import org.junit.jupiter.api.Test;

/** Lava lakes over the bedrock: rare but there, lava under open air, never touching the bedrock. */
class SkyDigLavaTest {
	@Test
	void lakesAreRareButThere() {
		int columns = 0, withLava = 0;
		for (int x = -400; x < 400; x++) {
			for (int z = -400; z < 400; z++) {
				columns++;
				if (SkyLava.lake(x, z, SkyDig.BEDROCK_DEPTH - 1.5) == DIG_LAVA) {
					withLava++;
				}
			}
		}
		double share = withLava / (double) columns;
		assertTrue(share > 0.01 && share < 0.08,"share of columns over a lake's lava: " + share);
	}

	@Test
	void lavaLiesUnderAirAndAboveTheBedrock() {
		for (int x = -200; x < 200; x++) {
			for (int z = -200; z < 200; z++) {
				boolean lavaSeen = false;
				for (double depth = 0.5; depth < SkyDig.BEDROCK_DEPTH; depth += 1.0) {
					int m = SkyLava.lake(x, z, depth);
					if (m == DIG_LAVA) {
						lavaSeen = true;
					} else if (m == DIG_CAVE) {
						assertTrue(!lavaSeen, "open air under lava at " + x + " " + z);
					}
				}
				assertEquals(DIG_NONE, SkyLava.lake(x, z, SkyDig.BEDROCK_DEPTH + 0.5));
			}
		}
	}
}
