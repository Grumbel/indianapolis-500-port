# Host time

What one frame costs on the host. Measured in December 2026 on an R36S
(`r36s-white`: RK3326, four Cortex-A35 cores, the performance governor at
1.512 GHz). The goal is the NTSC frame, 16.7 ms. The machine clock is
7 159 090 Hz, 455 clocks by 263 lines, so 59.8 frames per second.

`--stats` prints the same split. It is off unless asked, and a normal frame
does not time itself.

## One thread

Emulation and drawing run on the thread that calls `tick`. There is no worker
thread. `tick` runs one emulated frame. At the end of `Machine::run_frame` the
machine calls `frame()`, which draws and swaps before `run_frame` returns.
The copper, bitplanes and sprites are drawn inside that frame, one scanline
at a time. The OpenGL context is current on this thread, and the swap blocks
it. SDL's audio device has its own thread. The main thread only pushes
samples into the stream, from `pace()`. The `thread_local` buffers in
`display.cpp` are scratch for this one thread.

The costs below add. They do not overlap.

## How it was measured

The lap is a savestate: practice, the cockpit, the car stopped. The track,
the cockpit and the lap line are on screen. Other cars and smoke are not, so
a moving race is at least this much work.

The settings are the ones on that device, apart from skipping the intro, so
the savestate is what ran: new view, CPU 16×, flat lighting, no haze, no
shadows, no OpenGL mirrors, widescreen, 90°, the original cockpit picture.
`Indy89.sh` starts fullscreen with 4× MSAA. The window was 640×480. KMS/DRM,
the Mali EGL library.

Ninety frames after the load.

## A practice lap

CPU 16×, the new view, 4× MSAA. Wall time 7.10 s for 1.50 s emulated, 13 fps.

| | ms/frame |
|---|---:|
| GPU, blocked in the swap | 39.7 |
| 68000 interpreter | 20.7 |
| OpenGL draw, on the CPU | 7.8 |
| Copper, bitplanes, sprites | 6.6 |
| Blitter | 2.2 |
| Audio | 0.4 |
| Scene capture (the hooks) | 0.3 |
| Floppy | 0.07 |

The drive transferred no words during the lap. The scene capture's own
`update` is 0.03 ms. Keyboard, the CIAs and the rest of the host loop are
the other millisecond.

The same lap with the variants that fit on one line:

| | wall | interpreter | display | draw | swap or present |
|---|---:|---:|---:|---:|---:|
| New view, 4× MSAA, CPU 16× | 79 ms | 20.7 | 6.6 | 7.8 | 39.7 swap |
| New view, 1× MSAA, CPU 16× | 71 ms | 20.8 | 6.7 | 7.3 | 31.7 swap |
| New view, 4× MSAA, CPU 1× | 52 ms | 2.1 | 6.7 | 7.7 | 32.9 swap |
| Original picture, CPU 16× | 43 ms | 20.6 | 6.5 | | 13.4 present |

1× MSAA saves about 8 ms of the swap. CPU 1× removes the interpreter and
leaves the swap at 33 ms, about 19 fps. The original picture at CPU 16× is
23 fps. The upload and scale of that picture is 13 ms on top of the 6.5 ms
already spent building it.

The menu defaults are heavier than this device's file (OpenGL mirrors,
shadows, smooth lighting, light haze). With those, the whole present was
64 ms per frame at CPU 1× and 72 ms at CPU 16×, 4× MSAA, before draw and swap
were split. Mirrors draw the scene again.

The bitplane renderer still runs when the new view is on. The cockpit and
the lap line are taken from that framebuffer (`docs/graphics.md`).

## CPU speed

Headless, no window, same lap, 180 frames. The drive is idle.

| CPU | wall for 3.01 s emulated | interpreter | blitter | display | blits |
|---|---:|---:|---:|---:|---:|
| 1× | 1.78 s (1.69×) | 2.0 ms | 0.3 | 6.4 | 31 793 |
| 8× | 3.70 s (0.81×) | 11.7 ms | 1.1 | 6.5 | 110 322 |
| 16× | 5.36 s (0.56×) | 21.0 ms | 1.1 | 6.5 | 110 589 |

The blit count is the same at 8× and at 16×: the game has finished its
picture. 16× adds interpreter time and not blits. Headless, 8× is already
short of realtime, because the display is a flat 6.5 ms whenever a picture
is up. Early in the boot, before the screen is on, the display is 3.7 ms.

## What the interpreter is doing

A `profile` of 39 frames at CPU 16×, without the times above (profiling
slows the interpreter). 144 000 instructions per frame. About two thirds are
three waits:

- `$88d5e`: `move.w $9243e, d0` / `beq.s $88d5e`. The frame waits until the
  simulation has stored a step (`docs/graphics.md`). 27 000 trips per frame,
  37% of the instructions.
- `$941ba`: `btst.b #0, $9afa2` / `bne.s $941ba`. The frame-end routine at
  `$94180` polls this flag. 12 000 trips, 16%.
- `btst.b #6, $dff002` / `bne.s`, the blitter-busy bit of `DMACONR`, inlined
  in the fill routines at `$945c6`, `$94628`, `$9468a`, `$9472e` and
  `$94eae`. Together 9 000 trips, 13%. The blit has already been carried
  out. The CPU runs the wait out to a done-time that is multiplied by the
  CPU speed.

The fill code also has short `btst d4, d6` / `bne.s` loops at `$94806`,
`$9481a` and `$94830`, about 7% of the instructions. That is drawing, not
waiting.

## The disk

Floppy DMA is not where the host time goes.

| | disk | display | interpreter | wall |
|---|---:|---:|---:|---:|
| Boot, 180 frames, drive 1× | 0.15 ms | 3.7 | 2.0 | 1.22 s |
| Boot, 180 frames, drive 100× | 0.30 ms | 6.0 | 2.1 | 1.68 s |
| Skip intro, drive 100×, CPU 1×, 995 frames to the menu | 0.15 ms | 6.4 | 2.1 | 9.6 s |

Skip intro is what this device is set to. It covers 16.6 s of game time in
9.6 s, 1.7× realtime. Of that 9.6 s, 6.4 s is the bitplane renderer. The
100× drive moves 940 000 MFM words in the 995 frames and costs 0.15 ms per
frame. At 1× the same boot moves 94 000 words in 180 frames. Raising the
drive speed makes the display cost rise, because the picture comes on
sooner, and the disk cost barely moves.
