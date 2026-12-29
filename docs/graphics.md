# The 3D graphics

How the game draws its 3D view, and how the port's OpenGL renderer replaces it. Addresses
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

- World: 16 bit integers, z up, 6 units per foot (2 inches each).
- Angles: 65536 = full circle; heading 0 is +x, a quarter turn is −y.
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

The pictures were evidently rendered from a simple 3D model that is not on the
disk: about 20 flat faces for each half, four cylinders with white discs for the
wheels, seen in perspective from 65 units away at a height of 15. The corners in
`src/game/car_model.cpp` were recovered from the 16 largest pictures: guessed
once, then changed at random as long as fewer pixels differed. In the end 2 %
of the pixels did, mostly along edges and at the front wing.

## The world

The track is one true-scale 3D model of the Indianapolis Motor Speedway:
2.5 miles, all four turns, no repeated or moving pieces of scenery.

- x runs along the main straight, y from the infield (0) to the outside, so the
  main straight is at positive y. Main and back straight: x ±9900 (3300 ft),
  short chutes: y ±1980 (660 ft), turns: quarter circles around (±9900, ±1980).
- Cars are placed by position along the lap (0–`$9ab0`, one step is 2 units,
  decreasing while driving) and lateral distance from the inner edge, radius
  4742 in the turns. `$ab17e` turns that into x, y; `track_point()` in
  `src/game/track.hpp` does the same in floating point.
- Banking: beyond a lateral distance of 252 the ground rises by 0.1595 (9°),
  eased over the first and last 660 positions of each turn (`$91e7a`).
- The outer wall is 15 units high (2.5 ft); the driver's eyes and the reference
  point of the cars are also 15 above the ground.
- Fence posts: `$9ca78`+`$315a`, 120 pairs of points (upper edge of the wall,
  top of the post), one per 330 positions for the whole lap.
- Scenery lists: `$9e24a`, `$9e27c`, `$9e2ae`, `$9e2e0` have a list for each of 20
  sections of the track; `$9d4a2`…`$9df8a` have the ground and walls per
  section and detail level.

### Mirrors

Both show parts of one picture, 80x11 pixels at `$78514`: two lines of sky, then road
(`$95648`), and the pictures of cars less than 800 units behind (`$9531e`). `$956ca` copies the left
half to the left mirror and the right half to the right one. Positions in it are computed with a focal length
of 18 pixels (`$937b2`; 130° in all), the size and side of the cars with about twice that.
The glass is 40 pixels wide at each edge of the screen, lines 150–164; the first four
lines are always sky, which is how the renderer knows that there are mirrors.

### How real is it?

All static things and all positions are real 3D. These are tricks that only
work on a flat screen, and what the renderer does instead:

| Original | Here |
|---|---|
| No depth buffer; hand-made lists give the drawing order for each section, and leave out what is not visible from the track | everything at once, with a depth buffer |
| Cars are pictures from 16 or 32 directions | the 3D model the pictures were made from (see above); only the wheels are rounder |
| The ground is one infinite color; banking is only visible in the wall's shape, below which is a triangle fan to a point under the ground | a banked surface |
| The crowd is a pattern fixed to the screen. Practice draws the stands plain; qualifying keeps the pattern on some of them; a race has all of it (`$9d2f0` and `$9d2fe` test `$893e0`) | the same pattern on the stands, 8 units per pixel, with that choice |
| Walls far away become a zigzag line between their upper and lower edge | the wall |
| Lines (posts, wires, trunks) are one pixel wide at any distance | 2 units thick, fading out when thinner than a pixel |
| Trees and smoke have every other pixel missing | half transparent |
| Pit crews are flat figures facing the track | the same |
| Mirrors have only cars, sky and road | the whole scene, 110° wide in all |
| All faces of a color look the same | light from the sun that also makes the shadows: per face, or smoothed over edges of less than 50° (29° for the track); walls get a third of it, to stay white. Flat ground keeps the original's color |
| Clouds and horizon are infinitely far | the same |

## The OpenGL renderer

The emulated game is left alone, it draws its own picture as before.

- `game::load_world` reads the lists above once, when the first 3D picture is
  drawn, into one model for the whole track.
- `game::SceneCapture` is called when the CPU reaches the camera setup. It reads
  the camera's position and angles and all cars into a `Snapshot`. Smoke and
  flying parts are added when the handlers for moving points are called.
- It also follows all writes to the screen buffers. The blitter tells which bits
  of a word do not depend on the previous contents. Those written outside of
  the handlers are cockpit, text or menus and stay on top. The Escape menu
  copies the whole picture between buffers at `$971d8`. At its return the
  snapshot and overlay mask follow the copy, keeping the view still while
  the game swaps buffers.
- `game::Timeline` moves between the snapshots. The simulation makes 15 steps
  per second, which also limits the original's pictures; the scene is shown
  1.3 steps (about 90 ms) late, so that there is a next one to move towards.
  Cuts between cameras are recognized by the distance.
- `gl::Renderer` draws the model with a camera computed in floating point from
  the angles, then the emulated screen where it is on top. Screens without a
  scene are shown unchanged.
- Order: sky, ground, banking and markings by painter's order, then cars and
  scenery with a depth buffer (32 bit, reversed), trees and smoke last.
- Colors are palette indices until the last step, looked up per screen line,
  since the copper may change them.
- Haze mixes the sky's color in with distance; each car casts a black shadow,
  its model pressed flat on the track along the sunlight. Both are not in the original.

The mirrors are the same scene seen backward (`mirror_view`), drawn where the glass is; for a headset
they are a texture on it, by default a true reflection for each eye (`reflection`, docs/vr.md).

### Wide windows and the 3D cockpit

The original's screen is a 4:3 picture in the middle (`Renderer::render`). In a wider window the
view keeps its height and gets more degrees on both sides: 90° at 4:3, 106° at 16:9, 121° at
21:9, 143° at most; beyond that there are bars again. The bar with the lap information goes on in its color.

"Field of view" in the menu (outside a headset) replaces that 90°, one degree at a time from 60° to 140°. It scales the 3D view; the
original's picture stays where it is, so the cockpit lines up with the road at 90° and a 3D cockpit
follows the new field. A wide window still adds the same fraction on both sides. A headset keeps
the field it reports.

The original's cockpit ends in the middle of the wheels and mirrors. `upload_sides` draws the rest from
the pixels at the edge: the tire's tread, 14 more pixels of mirror and its end, the side of the body.
The 3D view in the mirrors gets as much wider. This also works behind the game's menu.

With the 3D cockpit (`own_car`, also used by headsets) only the upper 116 lines of the original's
screen are left, for lap information and messages. `src/look.hpp` turns the view; when it is not
straight ahead, the cockpit is 3D whatever the setting is.

## The port's tires

`src/game/tire.cpp` makes the texture of the player's wheels when the program
starts: tread (rubber grain, holes that show the wear), sidewall (ribs,
lettering) and rim (spokes). Each exists in 7 versions, one sharp, six blurred along the
turn by 1/64 to 1/2 of a turn. The shader mixes the two that are nearest to
what the wheel turns in 1/120 s, a shutter that is open for half of a 60 Hz
picture. The wheels turn at their true speed.
