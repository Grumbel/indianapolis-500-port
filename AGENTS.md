# Indianapolis 500 port

Goal: port the Amiga game to Linux, first by running the original code on
emulated chips, later with native enhancements. Modelled on the F/A-18
Interceptor port, whose 68000 core and blitter logic are used here.

- `src/m68k/` – 68000 interpreter. `build/cpu_sst <suite>/v1/*.json.bin` runs
  the SingleStepTests 68000 suite (https://github.com/SingleStepTests/m68000).
- `src/amiga/machine.*` – scheduler (one scanline at a time), interrupts, bus,
  registers, keyboard, disk DMA, boot stub; `display.cpp`, `blitter.cpp`,
  `paula.cpp`, `cia.*`, `floppy.*` – the chips.
- `src/main.cpp` – SDL2 front end, options, scripted input, disk copy saving.
- `docs/game.md` – what is known about the disk and the game code.

Rules:
- Never commit disk images or extracted game data.
- Test with `ctest --test-dir build` and `tests/smoke.sh DISK [OUTDIR]`; look
  at the screenshots. Headless runs are deterministic and about 10 times
  faster than real time.
