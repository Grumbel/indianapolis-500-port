# Indianapolis 500: The Simulation – Linux port

Port of the 1990 Amiga version of **Indianapolis 500: The Simulation**
(Papyrus Design Group / Electronic Arts) to Linux with C++ and SDL2.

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

    nix run . -- 'Indianapolis 500 ….zip'

or, with CMake, SDL2 and zlib installed (`nix develop` provides them):

    cmake -B build && cmake --build build
    ./build/indy500 'Indianapolis 500 ….zip'

`--help` lists the options. `--disk-speed 10` shortens loading,
`--cpu-speed 4` gives the 3D view a higher frame rate than an Amiga 500 could.

### OpenGL

`--opengl` draws the 3D view with OpenGL 3.3 at the resolution of the window,
with antialiasing (`--msaa N`). Cockpit, mirrors, text and menus stay as they
are. Alt+G switches between this and the original's picture. The frame rate is
still that of the game: combine it with `--cpu-speed 4` or more.
[docs/graphics.md](docs/graphics.md) describes how the original draws and how
this works.

## Controls

The game reads the Amiga keyboard, mouse and joystick:

| Host | Game |
|---|---|
| Arrow keys or keypad 8 / 4 / 6 / 5 / 2 | throttle, steering, brake, reverse; menu selection |
| Return, mouse click | select, "click to drive" |
| Space, Return | in the pits: choose, change |
| F1–F10, `,` `.` | car adjustments |
| Gamepad stick or d-pad, A / B | joystick, fire button |
| Click into the window / F12 | capture / release the mouse |
| F11 or Alt+Return | full screen |
| Alt+G | with `--opengl`: original / OpenGL 3D view |

Before the first drive the game asks a question about a pictured car, to be
looked up in the original manual. The `[a]` and `[a2]` dumps take any answer.

## Saving

The game saves to its own disk. The image you pass is never modified; changes
go to a copy in `$XDG_DATA_HOME/indianapolis500/` (usually
`~/.local/share/indianapolis500/`), which is used from then on. Delete it to
return to the original disk.
