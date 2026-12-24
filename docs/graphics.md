# The 3D graphics

How the game draws its 3D view, and how `--opengl` replaces that. Addresses
are those of the game code as loaded by the emulated machine (1 MB chip RAM,
hunk at about `$88xxx`–`$b5xxx`), found with the `ram` and `profile` script
commands. The code is relocatable; `src/game/scene.cpp` looks for the point
transform in memory and uses everything else relative to it.

## Screen

- Two buffers, 320x200 with 4 bitplanes one after the other (`$1f40` bytes
  each). `$97418` points to the one being drawn, `$97414` to the one shown.
  `$94180` finishes a frame, the vertical blank interrupt swaps (`$93ea8`).
- The 3D view is 320x124 pixels from line 24 (`+$3c0`). Below it come cockpit
  and mirrors, above it the lap information.
- About 5 pictures per second in a race on a 7 MHz 68000.

## Frame (`$88d5e`–`$891f8`)

1. Copy position, angles and other state from `$9243e` to `$893b2`, so that
   the interrupt driven simulation can go on.
2. `$9334c` builds the camera matrix.
3. Sky and ground: `$94cc6` for small pitch and roll angles, else triangles at
   infinite distance.
4. Walk the lists of the track section the camera is in; there is no depth
   buffer, only order. `$893d8`/`$893da`/`$893dc` hold the detail level.
5. `$a906a` sorts the cars and draws them between the parts of the scenery
   they can hide behind.
6. `$956ca` mirrors, `$b5104` flying parts and smoke, `$b0ff4` and `$95ac2` cockpit.

## Coordinates

Registers with a fixed meaning: `a4` = `$9ca78`, base of the 16 bit offsets in
the lists (also of the handlers); `a3` = `$80002`, table of transformed points;
`a5` = `$8471a`, table of coordinates.

- World: 16 bit integers, z up. One lap is `$9ab0` units.
- Camera: position `$93a26` (3 words), matrix `$93a36` (3 words forward, right,
  up for each world axis, 2.14 fixed point). "Up" is multiplied by `$44d1`/`$2000`
  = 2.15 for the projection. If the pitch exceeds `$d48`, all is halved
  (`$93a24`) to avoid overflows.
- Projection: `sx = 160 + 160*x/z`, `sy = 62 - 62*y/z`: 90° wide, with the pixel
  aspect of a 4:3 screen.
- Points are transformed once per frame. Their first word is the offset of the
  result in the `a3` table, or 0. A result has 7 words: offset of the point,
  forward, right, up, clip code, sx, sy. `$9320c` clears them all.

| Routine | Point | |
|---|---|---|
| `$93514` | cache, 3 indices | scenery; coordinates are in the `a5` table, 15 bits, transformed once each |
| `$936ba` | cache, x, y, z | moving things |
| `$9368a` | cache, x, y, z | directions: clouds, sky |
| `$937b2`, `$938f4` | | cars; smoke, which also scales a radius |

Clipping (`$93a48`, `$9b0f6`) is against the four sides of the view.

## Lists

Command = handler offset, then its data. `n` is stored minus one, polygon
corners minus two.

| Handler | Draws | Data |
|---|---|---|
| `$9caa6`, `$9cbd4`, `$9cd02` | polylines (static, moving, direction points) | n.b, color.b, { corners.w, points… } |
| `$9ce30` | polylines along the track, only near the camera | first segment, end, window, stride, line size, color, lines… |
| `$9ce96` | single lines | pairs of points; color and count in registers |
| `$9d188`, `$9d200`, `$9d278` | filled polygons (static, moving, direction) | like polylines |
| `$9cf68` | strip of quadrilaterals | n.b, color.b, offset of the points |
| `$9cfe8` | road markings made from two points | – |
| `$9d2f0`, `$9d2fe` | grandstands: pattern, or plain with less detail | like polygons |
| `$9d382` | polygons with every other pixel (trees) | like polygons |
| `$9d3fa` | circles with dither pattern (smoke) | pattern.b, color.b, point, radius |
| `$9ca78`, `$9ca8a` | nothing; remember a list for `$a906a` | |

Polygons are convex. `$9bca4` writes left and right edges into `$97564` and
`$97760`; `$9474e` (plain), `$9485c` (pattern) and `$94978` (dither) fill them
line by line with the blitter, including both edge pixels. That is why thin
strips stay visible. `$944d6` draws lines, one pixel wide. The pattern address
is computed from the screen address modulo 256, which turns the
pattern into noise.

## Cars

Pictures, not polygons. `$a951e` (from the track) and `$a96e2` (from above)
choose one by distance (21 or 11 levels, limits at `$ad7fe`, `$ad84c`) and
direction (16 or 32, mirrored for the other half) and `$94fe2` draws it at one
of 8 scales (`$ac008`) down to the next level.

A picture is: number of parts, then for each color, first line, number of
lines, and left and right column per line. Colors 12 and 9 are the team's.
Columns go through the scaling table; column 0 is the center, line 62 the
middle of the view. `$9531e` does the same for the mirrors.

## The OpenGL renderer

`--opengl` leaves the game alone, it draws its own picture as before:

- `game::SceneCapture` is called when the CPU enters one of the handlers
  above. It reads the list, transforms the points in floating point with the
  game's camera and stores triangles in the original order (no depth buffer).
- Meanwhile it follows all writes to the screen buffers. The blitter tells which
  bits of a word do not depend on the previous contents. Those written outside
  of the handlers are cockpit, text or menus and stay on top.
- `gl::Renderer` draws the scene that belongs to the buffer on display, and on
  top of it the emulated screen where the 3D view was not visible. Screens
  without a scene are shown unchanged.
- Colors are palette indices until the last step, looked up per screen line,
  since the copper may change them.

Differences on purpose: dither becomes transparency; thin polygons are widened
to at least 0.8 pixels; cars use a picture from a somewhat shorter distance,
with smoothed edges. The mirrors are still the original's.
