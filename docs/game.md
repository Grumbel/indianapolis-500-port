# The disk and the game code

Facts from the `[a]` dump (cracked by Skid Row & Valhalla); `[a2]` behaves the same.

- "NDOS" disk: standard 11-sector AmigaDOS tracks, but no file system.
- Boot block: calls exec `AvailMem(CHIP)` and `AllocMem(64, FAST)`, disables
  all interrupts, enters supervisor mode with `trap #0`, copies itself to
  address 0 and loads tracks 0–18 to address 0 up (skipping the first 1 KB,
  where it runs). It continues at `$a040` with the
  fast RAM address in `d6` and the free chip RAM in `d7`.
- The first stage at `$a040` shows the title picture and credits while it loads
  the game proper, a relocatable hunk file (`$3f3`) starting on track 19
  (loader at `$ae08`, track reader at `$b0be`).
- Memory: with fast RAM or at least 512 KB free chip RAM the game loads
  everything; otherwise it uses a reduced mode (flag at `$ab7d`). The
  emulated machine has 1 MB of chip RAM.
- Time base: CIA-A timer A at `$2e6b` E-clocks, 60 Hz on both PAL and NTSC,
  level 2 interrupt shared with the keyboard. The vertical blank is only used
  for swapping screens.
- Display: 320x200, 4 or 5 bitplanes, window `$2c81`–`$f4c1`.
- Input: mouse `JOY0DAT`, joystick `JOY1DAT`; the cursor keys are mapped to
  keypad 8 / 2 / 6 / 4. The keys are in [keyboard.md](keyboard.md).
- Saving "car setting 1" rewrites track 106; its sector 6 holds the data.
- Compared with other dumps, `[a]` differs in tracks 125–145, where those agree
  with each other, so `[a]` is damaged there; the title picture is affected.
  Tracks 106 and 148–159 differ between many dumps: 106 is saved settings,
  148–159 probably the saved instant replay (not verified).

More: [graphics.md](graphics.md), [simulation.md](simulation.md), [replay.md](replay.md).
