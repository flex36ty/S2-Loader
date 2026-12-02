# S2 Loader

A homebrew app for the **Nintendo Switch 2** that runs Switch and Switch 2 games from **your own dumps**, straight from the SD card.

- Plays **NUP**, **NSP** and **XCI** files, and the dumps made by [Game Vault](#game-vault).
- The game's code runs directly on the console's processor. No CPU emulation is needed.
- Two kinds of graphics: **Eden** (Eden's GPU core) and **Native** (S2 Loader's own version of the console's graphics API, over OpenGL or Vulkan).
- Each game has its own settings, saves, logs and crash reports.

> **Status: experimental.** Some games run, many don't yet, and the ones that do may be slow or crash. See [Compatibility](#compatibility).

S2 Loader comes with **no games and no keys**. You need games and keys dumped from your own console and cartridges.

| Switch 2 games | Switch games |
|---|---|
| ![S2 Loader's list of Switch 2 games](docs/screenshots/switch2-games.jpg) | ![S2 Loader's list of Switch games](docs/screenshots/switch-games.jpg) |

---

## Install

1. Download `s2loader.nro` from the [latest release](../../releases).
2. Copy it to the SD card as **`/switch/s2loader.nro`**.
3. For NSP and XCI files, put your console's keys at **`/switch/prod.keys`** (dumped from your own console).
4. Put your games in **`/switch/s2loader/`**, either loose or one folder per game.
5. Open S2 Loader from the homebrew menu.

## Using it

| Button | What it does |
|---|---|
| **A** | Start the selected game |
| **X** | The game's settings (graphics, frame rate, resolution, logs, ...) |
| **ZL / ZR** | Switch between All, Switch 2 and Switch games |
| **−** | Switch between list and grid view |
| **R** | Open Game Vault |
| **B** | Exit |

The first start of a game takes longer: S2 Loader prepares its code and copies anything kept for it before.

### Graphics

Each game can use one of two kinds of graphics, chosen in its settings (**X**):

- **Eden**: the game's own graphics driver, running on Eden's GPU core.
- **Native**: S2 Loader's own version of the console's graphics API (NVN). It runs over OpenGL, or directly over Vulkan when there's an empty file named `vulkan` in the game's data folder.

Which one works better depends on the game.

## Where things are on the SD card

| What | Where |
|---|---|
| The app | `/switch/s2loader.nro` |
| Your games (NUP, NSP, XCI) | `/switch/s2loader/` |
| A game's saves, settings and shaders | `/switch/s2loader/data/<game>_<id>/`, for example `metroid_dread_89917572528eaf73` |
| Settings for all games | `/switch/s2loader/data/settings/` |
| A game's logs and crash reports | `/switch/s2loader/logs/<game>_<id>/` |
| S2 Loader's own log | `/switch/s2loader/logs/s2loader/` |

Games and data from older versions are **read but never changed**: `/switch/nuplauncher` (NUP Launcher), `/nx2-relink` and `/switch/nx2-relink`. A game's saves are copied from there once, checked, and used from the new folder after that.

### Crash reports

When a game crashes, start it once more. S2 Loader then saves everything about the crashed run in one folder:

`/switch/s2loader/logs/<game>_<id>/crashes/<date>_<time>/`

It holds the crash report, the run's log, its flight recording (where every thread was just before the end) and `build.txt`, which says which build ran. The ten newest crashes are kept. If you report a problem, send that folder.

## Game Vault

Game Vault backs up and restores games, updates and saves, and makes dumps that S2 Loader can play. Press **R** in S2 Loader to open it, and press the **right stick** in Game Vault to come back. S2 Loader looks for it at `/switch/game-vault.nro`. Game Vault's folders (`/gamevault/...`) are only read, never written.

## Compatibility

S2 Loader runs a game's own code as a guest inside a homebrew app. Each game expects a whole console to itself: its own memory layout, system services it's allowed to use, and its own graphics driver. Where S2 Loader doesn't yet provide what a game expects, the game crashes or doesn't start. Most crashes seen so far are memory faults in graphics, not missing system services.

Games tried so far include Super Mario Bros. Wonder, The Legend of Zelda: Tears of the Kingdom, Metroid Dread, Animal Crossing: New Horizons, Hades II, Hollow Knight: Silksong, Mario Kart World and Pokémon Legends: Z-A. Each of them has run to some degree, and each still has problems: crashes, wrong graphics or low speed. How far a game gets changes from build to build.

## Building from source

You'll need:

- [devkitPro](https://devkitpro.org) with devkitA64 and libnx, plus the Switch 2 libraries this project builds against (`libounce`, `portlibs/switch2`).
- Python 3 with Pillow.
- For the Eden graphics: [eden-nx2](https://git.eden-emu.dev/Takoroka/eden-nx2) (commit `a2aa4d9`) cloned **next to** this folder as `../eden-nx2`. Its source is used as is.

Building the Eden graphics core (once, and again when it changes):

```sh
python tools/edenover.py      # S2 Loader's few changes to Eden's files, made as copies in build/eden-over
python tools/edenshaders.py   # Eden's built-in shaders
python tools/edencore.py      # build/eden-core/libedencore.a (Eden's libraries are fetched into build/eden-deps)
python tools/edenglue.py      # S2 Loader's side of Eden (build/eden-glue)
```

Building S2 Loader:

```sh
NX2_EDEN=1 python tools/build.py launcher-test --target switch2 --work build/work --out build/out
```

This makes `build/out/s2loader-switch2.nro`. Without `NX2_EDEN=1` the app is built without the Eden graphics.

### What's in this repository

| Folder | What |
|---|---|
| `runtime/` | The app: the launcher, the loader that runs a game, the system-call and service layer, Native graphics (`nvn2.c`, `glvk.c`) |
| `tools/` | Build tools, and tools for reading logs, crash reports and shaders on a PC |
| `build/eden-glue/`, `build/eden-shim/`, `build/translator/` | S2 Loader's code around Eden's graphics core |
| `docs/nx2-relink.md` | The README of nx2-relink, the project S2 Loader started from, including its PC tool `nxrelink.py` |

## Credits and licenses

- **[nx2-relink](https://github.com/Olmectron/nx2-relink)** by Olmectron (MIT): the project S2 Loader is built on. Its license is in `LICENSE`.
- **[Eden](https://git.eden-emu.dev/eden-emu/eden)** (GPL-3.0-or-later): its GPU core, shader recompiler and graphics services are built into the app. **The released `s2loader.nro` therefore comes under the GPL-3.0**, whose text is in `LICENSE-GPL-3.0`. All of S2 Loader's source is in this repository, and Eden's own source is at the link above.
- **nxnative** by seedds (MIT): its notes on the console's texture layouts were used as a reference.
- **[stb_image](https://github.com/nothings/stb)** by Sean Barrett (public domain / MIT).
- **Liberation Serif Italic** (SIL Open Font License), from devkitPro's examples, given to games that need a font.

S2 Loader's own code is under the MIT license, like nx2-relink.

S2 Loader is not affiliated with or endorsed by Nintendo. Nintendo Switch and Nintendo Switch 2 are trademarks of Nintendo. Use S2 Loader only with games and keys you dumped yourself.
