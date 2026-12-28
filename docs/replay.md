# The instant replay

**Keyframes, not inputs.** The game stores where the cars were in every step of
the simulation and never simulates again. The simulation uses random numbers,
so inputs alone would not do.

## Recording

`$af6ca`, called at the end of `$a9932` in every step (15 per second), writes one
record of 198 bytes: for each of the 33 cars three words

| Word | |
|---|---|
| position along the track | 0–39599 |
| distance from the inner side × 16 | |
| heading | 65536 = full circle, relative to the track |

into a ring at `$d1b20`–`$e0262`: 300 records = **20 seconds**, 59 400 bytes.
`$e0600` is the write pointer, `$e0604` the count. `$af602` clears it all.

Smoke and debris go to a second ring of 16-byte entries (`$e060a`–`$e212a`):
the address of the car record they belong to and the six words the effect was
started with. `$b517c` is "record, then show"; the replay calls `$b5182`, which only
shows.

What is not recorded: steering, wheel speeds, engine, pitch and roll. The replay's
engine sound is therefore computed from how fast a car moves between records, with
its Doppler shift (`$afb1c`).

In a race the game also remembers one car to watch for each of the *leader* and
*crash* cameras (`$af380`, `$e0606`, `$e213e`).

## Playing

`$af7d6` starts it: `$af288` first record, `$af28c` last, `$af284` current.
From then on bit 1 of `$9273a` sends each step to `$afa5c` instead of the physics:

1. `$b02b8` keys and mouse on the control panel.
2. `$b00d8` moves the current record by the bits of `$af392`: 0 pause, 1 single
   step, 2 fast (4 records per step), 3 backward.
3. The cars' replay records (`$e0328`, `$16` bytes each) are filled in and sorted
   (`$b04d4`).
4. The camera (`$b08e4`, `$b0ce0`), by the view in `$af395`: in car, behind, leader or
   crash, track, sky, TV.
5. Smoke and debris of that record, sounds.

The same drawing code as when driving follows. That is why this port's OpenGL view,
which reads the drawing code's camera and car list (docs/graphics.md), works in
the replay without knowing about it, and why the replay also has 15 pictures per
second until the port interpolates them.

Keys: `P` pause; Space, Tab, Backspace change the view; `,` and `.` slow and fast
rewind; Esc leaves. The whole set, including the cursor keys, is in
[keyboard.md](keyboard.md).

## On the disk

The game offers to save a replay. Tracks 148–159, which differ between
dumps, have about the right size (12 tracks = 67 584 bytes; ring 59 400 bytes
plus the events 6 944): probably that is the place. Not verified.
