<h4 align="center"><a href="/readme.md">English</a> | <a href="/readmeRU.md">Русский</a></h4>

<p align="center"><img src="/docs/images/logo.png" width="200"></p>
<h1 align="center"><b>GTASaCraft</b></h1>
<h4 align="center">Play GTA San Andreas as a Minecraft player</h4>
<p align="center">
    <a href="https://github.com/IvanSobolev/GTASaCraft/releases">
        <img alt="Latest Release" src="https://img.shields.io/github/v/release/IvanSobolev/GTASaCraft?label=tag&color=64B5F6&style=flat">
    </a>
    <a href="https://github.com/IvanSobolev/GTASaCraft/">
        <img alt="Stars" src="https://img.shields.io/github/stars/IvanSobolev/GTASaCraft?color=4B95DE&style=flat">
    </a>
    <a href="https://github.com/IvanSobolev/GTASaCraft/">
        <img alt="Forks" src="https://img.shields.io/github/forks/IvanSobolev/GTASaCraft?color=4B95DE&style=flat">
    </a>
    <a href="/LICENSE">
        <img src="https://img.shields.io/badge/license-MIT-2B6DBE.svg?style=flat">
    </a>
</p>
<h4 align="center"><a href="/CHANGELOG.md">Changelog</a> | <a href="/docs/DESIGN.md">How it works</a></h4>

## About the Project

GTASaCraft puts Steve into GTA San Andreas. You move with Minecraft's physics, carry Minecraft's inventory, place blocks and dig up Los Santos, while GTA's missions, traffic and police go on as usual.

Neither game is rewritten. Minecraft runs hidden in the background and handles the player, items and blocks. GTA handles its own world and draws everything. A GTA plugin and a Minecraft mod exchange data through shared memory.

The project is a fork of [SkyCraft](https://github.com/chasmlol/SkyCraft) by chasmlol, which does the same for Skyrim. The Minecraft half comes from there and was extended for GTA; the GTA half was written for this project. It was created for a [YouTube video](https://youtu.be/PkNE0gQ7Ei8).

**This is an early version: expect bugs and back up your saves. The default branch contains the stable version of the project.**

## Screenshots (v0.1.0)

<p align="center">
    <img src="/docs/images/steve-grove-street.jpg">
</p>
<p align="center">
    <img src="/docs/images/digging.jpg" width="49%">
    <img src="/docs/images/train.jpg" width="49%">
</p>

## Features

- Minecraft movement, health, hunger, inventory and crafting in San Andreas.
- Steve replaces CJ everywhere: in third person, in vehicles and in cutscenes.
- Blocks can be placed anywhere. Cars crash into them, and pedestrians and traffic go around them.
- GTA's ground and roads can be dug up. Cars and pedestrians fall into the holes, and there are ores underground.
- Pedestrians and police can be fought with Minecraft weapons, and crimes earn wanted stars.
- Minecraft's monsters come out at night, and GTA's characters fight them.
- GTA's weapons turn into Minecraft items: brass knuckles become a sword, a shotgun becomes a crossbow with Multishot. Body armour becomes a chestplate, and restaurant meals become food.
- Every GTA save slot keeps its own copy of the Minecraft world.
- Trains derail at dug-up rails, break through ordinary blocks and brake in front of bedrock.
- The Nether and the End work, and you can ride through portals in a vehicle. The End portal is at Area 69.
- Minecraft's light sources light up GTA's streets, and GTA's headlights and explosions light up blocks.

## Run Requirements

- **GTA San Andreas 1.0 US** for PC. Other versions, including the Definitive Edition, are not supported.
- An ASI loader, for example [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader) (32-bit).
- A Microsoft account that owns **Minecraft: Java Edition**.
- 64-bit Windows, about 3 GB of free RAM and 1.5 GB of disk space for Minecraft.

## Installation

1. Download `GTASaCraft-<version>.zip` from [Releases](https://github.com/IvanSobolev/GTASaCraft/releases).
2. Unpack it into the GTA San Andreas folder, so that `GtaCraft.asi` is next to the game's `.exe`.
3. Start GTA. The first time, a Prism Launcher window opens: sign in with your Microsoft account and go back to the game. Minecraft 26.3 and Java are downloaded automatically.
4. From then on, Minecraft starts and closes together with GTA.

To uninstall, delete `GtaCraft.asi`, `GtaCraft.ini` and the `GtaCraft` folder. Minecraft, your sign-in and your Minecraft worlds are in `%LOCALAPPDATA%\GTASaCraft`; deleting that folder deletes them too.

If something goes wrong, look at `GtaCraft.log` in the GTA folder. Settings are in `GtaCraft.ini`.

## Controls

Most keys work as in Minecraft. The exceptions are:

| Key | Action |
|---|---|
| `G` | Get into the nearest vehicle (`Shift + G` as a passenger) |
| `F` / `Enter` | Get out of the vehicle |
| `Tab` | Answer the phone |
| `Esc` | GTA's menu, or close a Minecraft screen |
| `O` | Minecraft's menu |
| `F10` | Show or hide debug text |
| `F11` | Turn the mod off or on (play as CJ) |

## Build Instructions

You need **Visual Studio 2026** (Desktop development with C++), **JDK 25** and Git.

1. Clone the repository and the GTA SDK:
```bat
git clone https://github.com/IvanSobolev/GTASaCraft.git
cd GTASaCraft
git submodule update --init gta/plugin-sdk
```
2. Build both halves and pack them into `dist\`:
```bat
powershell -ExecutionPolicy Bypass -File tools\package.ps1
```

To build only the GTA plugin, run `gta\build.bat`. To build only the Minecraft mod, run `gradlew build` in the `fabric` folder. The first build also compiles plugin-sdk, so it takes longer.

| Folder | Contents |
|---|---|
| `gta/` | GTA San Andreas plugin (C++) |
| `fabric/` | Minecraft mod (Java, Fabric) |
| `protocol/` | Shared memory layout used by both halves |
| `tools/` | Packaging and test tools |

## Contributing

GTASaCraft welcomes most pull requests, provided they comply with the [Contributing Guidelines](/.github/CONTRIBUTING.md).

## License

GTASaCraft is free software under the [MIT License](/LICENSE): you can use, study, change and distribute it as long as you keep the copyright notice. The licenses of the libraries it uses are listed in [THIRD-PARTY-NOTICES.md](/THIRD-PARTY-NOTICES.md).

This is a fan project. It is not affiliated with Rockstar Games, Take-Two, Mojang or Microsoft, and it contains no files from either game.
