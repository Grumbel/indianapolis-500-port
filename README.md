# Indianapolis 500: Spec-89

Port of the 1990 Amiga version of **Indianapolis 500: The Simulation**
(Papyrus Design Group / Electronic Arts) to Linux with C++ and SDL3.

The original game code runs on an emulated Amiga: a 68000 interpreter plus the
chips the game programs directly (copper, bitplanes, sprites, blitter, Paula
sound and disk DMA, CIAs). No Kickstart ROM is needed. Title, demo, practice,
qualifying, races, and loading and saving car settings go through the original
code.

## Requirements

The original game disk as an ADF image, or the ZIP file it came in. It is not
part of this repository and must not be committed. Dumps known to work:

| TOSEC name `Indianapolis 500 - The Simulation (1990)(Electronic Arts)…` | |
|---|---|
| `[a2]` | good, recommended |
| (no flag), `[cr]`, `[cr2]`, `[cr3]` | start; less tested |
| `[a]` | playable, but data in 10+ tracks is damaged: wrong colours in the title picture |
| `[cr Angels - Defjam - Genesis]`, its `[a]`, `[cr PDX][m Decay]` | do not start: their boot blocks need more of AmigaOS |

## Build and run

    nix run .

or, with CMake, SDL3 and zlib installed (`nix develop` provides them):

    cmake -B build && cmake --build build
    ./build/indy89

In `nix develop`, `indy89-build` builds, `indy89-run` builds and starts it and `indy89-run-gdb` does so in
the debugger; the files go to `/tmp/indy89-build` or `$INDY89_BUILD_DIR`.

Put an ADF image, or a ZIP file with one inside, in the current directory.
Passing that file on the command line or in `$INDY89_DATA` works as well. If there is
none, the port asks for it in a window and remembers it.

`--help` lists the options. `--version` prints the version from the `VERSION`
file. A Nix build of a `-dev` version appends `.<commit count>+g<short hash>`
(`0.1.0-dev.1615+gf1fb306`); a release build uses the file as it is.
`--skip-intro` goes straight to the game's menu (on
dumps that take any answer to the question at the start). "Skip intro" in the
port's menu keeps that choice for later starts. `--disk-speed 10`
shortens loading. The processor
runs at 8 times (R36S: 4 times) the speed of an Amiga 500 unless changed in the menu or with
`--cpu-speed 1`: the original drew only 4 or 5 pictures per second.

### OpenGL

The 3D view is drawn with OpenGL 3.3 at the resolution of the window, with
antialiasing (`--msaa N`), from a model of the whole track that is read from the
game's data. Motion is smooth, although the game itself makes only 15 steps per
second; cars are 3D models recovered from the original's pictures, with shadows, and haze shows how far away things
are. All of this can be changed under "Graphics" in the menu (F12). Cockpit,
text and menus stay as they are. The mirrors show the 3D scene, and the sun gives cars and track
some shape ("Lighting": original, flat or smooth).

In windows wider than 4:3 the 3D view fills the whole width, whatever the shape of
the window; the original's cockpit is continued to both sides. Menus and
title pictures stay 4:3. "Wide windows" turns this off. "Field of view" is how
wide that 4:3 picture is. The menu sets it one degree at a time, from 60 to 140
degrees, and 90 degrees matches the original. Wider shows more of the track.
Narrower shows less. The original cockpit picture stays put, so it matches the
road at 90 degrees. A headset uses its own field of view. "Cockpit: 3D", the default, puts a
model of the car around the driver, as in a headset, with either wide mirrors or real reflections.
For a clearer view behind, set "Own car in reflections" to "hidden" in Graphics.
This keeps the angle of the real mirrors and hides your car and its shadow in them.

Alt+G switches between this and the original's picture; `--no-opengl` does
without OpenGL.

### Headset

`indy89 --vr DISK` plays in a headset through OpenXR (SteamVR, Monado,
WiVRn): look around freely from the driver's seat, with real depth. The port
menu can start and stop that session after the game is running: Graphics,
VR Headset, with on, off and auto. Auto returns the window to the ordinary
picture while the headset is off, and to the headset when it is put back on.
Ctrl+R or a press on the right
stick makes the present position of the head the driver's. See [docs/vr.md](docs/vr.md).

[docs/simulation.md](docs/simulation.md) explains the physics and the other drivers,
[docs/replay.md](docs/replay.md) the instant replay,
[docs/keyboard.md](docs/keyboard.md) the keys.
[docs/graphics.md](docs/graphics.md) describes how the original draws and how
this works.

## Controls

The game reads the Amiga keyboard, mouse and joystick. Mouse and keyboard
stay on that path. A gamepad, joystick or steering wheel writes the steering
angle, throttle and brake itself.

| Host | Game |
|---|---|
| Arrow keys or keypad 8 / 4 / 6 / 5 / 2 | throttle, steering, brake, reverse; menu selection |
| Return, mouse click | select, "click to drive" |
| Space (back: Backspace), Return | in the pits: choose, change |
| F1–F10, `,` `.` | car adjustments |
| Click into the window | capture the mouse |
| F12 | the port's menu: savestates, graphics, controls; releases the mouse |
| F11 or Alt+Return | full screen |
| Alt+G | original / OpenGL 3D view |

| Gamepad, joystick or wheel | |
|---|---|
| Left stick or wheel | steering. A wheel keeps a proportion of full lock and holds the center. A stick is finer around the center and allows less lock as speed rises. The menu can force either response. "Steering amount" scales it: 100% is full lock at full deflection. |
| Triggers or pedals | throttle and brake, analog. On a gamepad the right trigger is throttle and the left is brake. Customize assigns either trigger, or a stick, to either pedal. Two pedals are throttle then brake. Three are clutch, throttle, brake, and the clutch is ignored. A wheel with no pedals uses a separate pedal board. |
| Right stick | look around, on a gamepad (see below). One layout uses it for the pedals instead |
| A, B | full throttle, brake; select in menus |
| Brake, pressed again at a standstill | reverse, until the throttle is used |
| LB, RB (the shoulder buttons) | previous / next screen (F1–F10, and the pit crew in the pit box) |
| D-pad or hat, up / down | up and down on the screen shown, hold to repeat |
| D-pad or hat, left / right | previous / next item on that screen (Shift+Tab / Tab): the wheels, or the front and the rear |
| X | hold the speed (key C); in menus Space |
| Y | Return: in the pit box, carry out the change (fuel, tires) |
| Back | Escape: the game's menu |
| Start | the port's menu |

The d-pad and the hat are a 4-way gate: a diagonal does nothing. Up follows
the picture. On the standings, wings, rubber, shocks and cambers the
original's increase moves the marker down, or scrolls the list down the pole.

"Layout" under Controls is one of three:

- **default** — the table above.
- **gas and brake on the right stick** — up is gas and down is brake, both analog. Looking around stays on the default layout.
- **custom** — "Customize" learns each axis and each button: choose a row and move that control. The assignment is kept. Start still opens this menu.

In the port's menu the d-pad and the left stick move, A selects and B goes back, on every layout. A plain joystick's buttons follow the layout. Its axes stay under "Joystick mapping".

A wheel is preferred when a wheel and a gamepad are both plugged in. "Joystick
mapping" under Controls assigns a plain joystick: choose a row and move that
control. The assignment is kept for that device. With no assignment, the first
axis steers, and the hat and face buttons match a gamepad. Menus listen to the
hat and the buttons.

The right stick can work in three ways ("Right stick: look around" under "Controls"), when the layout leaves it free to look:

- **turn, click: ahead** (at first): turns the head, which stays there when the stick is released. A
  click on the stick looks ahead again.
- **point (360 degrees)**: the direction of the stick is the direction to look in: up is ahead, right
  is right, down is behind. Released, it is ahead again.
- **off**.

Away from straight ahead the cockpit is always the 3D one, since the original's
picture shows only one direction. Needs OpenGL; in a headset the head does this.

Before the first drive the game asks a question about a pictured car, to be
looked up in the original manual. The `[a]` and `[a2]` dumps take any answer.

## Saving

**Savestates**: "Save state" and "Load state" in the menu, ten slots with date
and picture, kept per disk in `$XDG_STATE_HOME/indy89/savestates/`. They do
not contain the disk: loading one keeps what the game saved in the meantime.

The game saves to its own disk. The image you pass is never modified; changes
go to a copy in `$XDG_STATE_HOME/indy89/files/` (usually
`~/.local/state/indy89/files/`), which is used from then on. Delete it to
return to the original disk.

## Other systems

The 3D view on Windows is OpenGL 3.3, as on Linux. The web page and the R36S
use OpenGL ES 3.0 (WebGL 2 on the web). ES 2.0 cannot run these shaders: they
need texture arrays, integer attributes and `texelFetch`.

Builds are published at <https://indy89.github.io/>. The page sources are
`website/`; the deploy repository only publishes what CI uploaded. Each of
Windows, the R36S and the browser build is published on its own, so one
failure leaves the previous file for that system in place.

    nix build .#indy89-win64-zip            # indy89-<version>-win64.zip
    nix build .#indy89-wasm                 # index.html, indy89.js, indy89.wasm
    nix run .#indy89-wasm                   # serve that page on port 8766
    nix build .#indy89-r36s-portmaster-zip  # PortMaster zip for the R36S
    nix build .#site                         # the whole website, from this tree

The original disk is not in any of these. The web page asks for it and keeps
it in the browser. On the R36S, put an ADF image, or a ZIP file with one
inside, into `ports/indy89/` before starting the port. Windows: put that file
in the same folder as `indy89.exe` and start it. A command prompt can pass
the file, and dropping it on the program does the same.
