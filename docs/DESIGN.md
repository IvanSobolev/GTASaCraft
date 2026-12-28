# How GTASaCraft works

GTASaCraft runs two real games side by side. Neither is rewritten: the mod only translates between them. If a change re-implements a Minecraft mechanic in C++ or a GTA mechanic in Java, it goes against the design.

## Who is in charge of what

| | Minecraft | GTA San Andreas |
|---|---|---|
| Player | Position, physics, health, hunger, inventory | CJ follows Minecraft's player as a puppet |
| World | Blocks, monsters, dug cells | Map, pedestrians, traffic, missions, police, saves |
| Picture | Hand, HUD, screens, block meshes | Draws everything in its own Direct3D 9 frame |
| Input | Gets almost every key | Has the window focus and passes keys on |

While GTA animates CJ itself (vehicles, cutscenes, shops), it takes over the player, and Steve's body is pinned to CJ's bones.

## The link

`GtaCraft.asi` creates the shared memory `Local\GTASaCraft_v1` and Minecraft opens it. It holds the latest state of both players, ring buffers for input, collision, events and render data, tables of actors and entities, and the overlay's pixels.

`protocol/gtasacraft_protocol.h` is the single source of truth for the layout. `Proto.java` and `tools/fake_game.py` mirror it. Any change has to be made in all of them, together with `kVersion`.

Coordinates in the protocol are always Minecraft's. One GTA unit is one block: `mc = (gta.x, gta.z, -gta.y)`.

## Main systems

- **Collision.** GTA's collision near the player is sent to Minecraft as triangles and small voxels. Minecraft adds them to its own collision queries, so its movement code runs unchanged.
- **Digging.** Minecraft decides which cells are dug. GTA drops contacts inside them and cuts them out of the picture with the stencil buffer.
- **Blocks in GTA.** Minecraft's solid blocks near the player become invisible GTA buildings, so cars and pedestrians collide with them. GTA's path nodes under blocks are closed.
- **Combat.** Pedestrians and vehicles get invisible stand-ins in Minecraft, so its weapons work on them. Minecraft's monsters get stand-ins in GTA, so its characters fight them.
- **Items.** New weapons, armour and meals that CJ gets are reported to Minecraft, which gives its own counterparts.
- **Saves.** Minecraft keeps a copy of its world for each GTA save slot and restores it when that save is loaded.
- **Other dimensions.** In the Nether and the End, GTA's map is hidden and only Minecraft's blocks remain.
- **Launching.** The plugin unpacks a portable Prism Launcher to `%LOCALAPPDATA%\GTASaCraft` and starts Minecraft hidden.

Each file in `gta/src` describes its part in more detail at the top.

## Testing without GTA

- `tools/fake_game.py` takes GTA's place: it creates the shared memory, streams a flat floor and a staircase, and prints Minecraft's player state.
- `tools/test_mc.sh` runs it together with a development Minecraft.
- `tools/run_guest.ps1` starts a second Minecraft client for multiplayer tests on one PC.

## Origin

The design and the Minecraft half come from [SkyCraft](https://github.com/chasmlol/SkyCraft) by chasmlol, which does the same for Skyrim. That is why many classes start with `Sky`, and why some names and comments still mention Skyrim: there it means the game Minecraft is linked to.
