# Contributing to GTASaCraft

Thank you for your interest in contributing to GTASaCraft! The project puts a real Minecraft player into GTA San Andreas: Minecraft keeps running its own logic, GTA keeps running its own world, and the mod only translates between them.

Please take a moment to review these guidelines before submitting issues or creating pull requests.

---

## Crashes & Bugs

If you find a bug, please log it in the [Issues](https://github.com/IvanSobolev/GTASaCraft/issues) tab.

Before reporting a bug, please make sure:
*   **Has it been reported?** Check the open issues to see if it is already being tracked.
*   **Has it already been fixed?** Check if the bug is still present in the **`develop`** branch, as it might have already been resolved there.
*   **Is it caused by another mod?** Try again with GTASaCraft as the only mod in a clean GTA San Andreas 1.0 US.

When submitting a bug report, please provide:
1.  **A clear description** of the problem and the expected behavior.
2.  **Step-by-step instructions** to reproduce the issue.
3.  **Your environment details:** GTA version, ASI loader, other installed mods, Windows version, graphics card.
4.  **Logs:** `GtaCraft.log` from the GTA folder and Minecraft's `latest.log` (`%LOCALAPPDATA%\GTASaCraft\Prism\instances\GTASaCraft\.minecraft\logs\`).

---

## Feature Requests

If you have an idea, feel free to open a feature request in the [Issues](https://github.com/IvanSobolev/GTASaCraft/issues) tab.

Please keep the core philosophy in mind:
*   **Neither game is rewritten.** If a feature re-implements a Minecraft mechanic in C++ or a GTA mechanic in Java, it will likely be declined.

When requesting a feature, please describe:
1.  What exactly you would like to see added.
2.  What problem this feature solves.
3.  Which game should be in charge of it: Minecraft or GTA.

---

## Code Contributions

If you want to fix a bug or implement a new feature yourself, we welcome your Pull Requests!

### Rules & Workflow:

1.  **Target Branch:** All pull requests must target the **`develop`** branch. The `main` branch is reserved for stable releases only.
2.  **Discuss Before Working:** For major changes, please **open an issue first** to discuss your ideas.
3.  **Shared Memory Protocol:** `protocol/gtasacraft_protocol.h` is the single source of truth. If you change it, update `Proto.java` and `tools/fake_game.py` as well, and bump the version in all of them.
4.  **Performance Focus:** Code in hot paths (rendering, collision export, per-frame hooks) should not cause performance regressions.
5.  **No Game Files:** Never commit files from GTA San Andreas or Minecraft.
6.  **Testing:** Run `gradlew build` in `fabric/` and `gta\build.bat`, then check your changes in the game. Untested code will not be merged.

Thank you for helping us make GTASaCraft better!
