# Indianapolis 500: Spec-89

Goal: port the Amiga game to Linux, first by running the original code on
emulated chips, later with native enhancements. Modelled on the F/A-18
Interceptor port, whose 68000 core and blitter logic are used here.

- `src/m68k/` – 68000 interpreter. `build/cpu_sst <suite>/v1/*.json.bin` runs
  the SingleStepTests 68000 suite (https://github.com/SingleStepTests/m68000).
- `src/amiga/machine.*` – scheduler (one scanline at a time), interrupts, bus,
  registers, keyboard, disk DMA, boot stub; `display.cpp`, `blitter.cpp`,
  `paula.cpp`, `cia.*`, `floppy.*` – the chips.
- `src/amiga/savestate.cpp` – savestates. New machine state must be added there
  (and the savestate format `VERSION` in that file increased). `src/slots.hpp`
  is the file format.
- `VERSION` – the port's version (`0.1.0-dev` on master). Nix appends
  `.<revCount>+g<rev>` for a `-dev` build and passes `-DPROJECT_VERSION_FULL`.
  Not the savestate format number.
- `website/`, `nix/site.nix` – the page at https://indy89.github.io/. CI
  publishes Windows, the R36S and WebAssembly separately;
  `indy89/indy89.github.io` only deploys.
- `src/main.cpp` – SDL3 front end, options, scripted input, disk copy saving;
  `src/menu.hpp`, `src/settings.hpp` – the port's menu and its settings.
- `src/look.hpp` – the driver's head, turned by the right stick.
- `src/intro.hpp` – skip the intro (`--skip-intro`, or "Skip intro" in the menu); it recognizes the screens by their looks.
- `src/game/locate.*` finds the game's code, `controls.*` injects analog input.
- `src/game/world.*` – loads the track's model from the game's lists;
  `scene.*` reads camera, cars and smoke of each picture and tracks which pixels
  are 2D overlay; `timeline.*` interpolates; `car_model.*`; `track.hpp`.
  `src/gl/renderer.*` draws it all with OpenGL.
- `src/gl/vr.*` – OpenXR session (`--vr`, or Graphics, VR Headset: on, off or auto, docs/vr.md); `src/gl/view.hpp` has the
  geometry of the eyes. `vrshot` in a script tests it without a headset.
- `src/game/tire.*` – the texture of the player's tires, also blurred by their motion.
- `--handheld` (default on the R36S) – `gl::Renderer`'s way for tile based GPUs; works on
  the desktop for tests. Shader changes have to be looked at with and without it.
- `docs/graphics.md` – the game's 3D graphics: formats, routines, addresses.
- `docs/performance.md` – host time per frame on the R36S, and `--stats`.
- `docs/simulation.md`, `docs/replay.md` – physics, other drivers, replay.
- `docs/game.md` – what is known about the disk and the game code.

Rules:
- Never commit disk images or extracted game data.
- `SceneCapture` only observes: `--opengl` must not change the emulation.
- `glshot` in a script takes an OpenGL picture, also headless; compare it with
  `shot` from the same frame.
- Test with `ctest --test-dir build` and `tests/smoke.sh DISK [OUTDIR]`; look
  at the screenshots. Headless runs are deterministic and about 10 times
  faster than real time.
