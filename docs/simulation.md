# The simulation

How the game drives the cars, read from the code. Addresses are those of the
running game in the 1 MB machine of this port; the game is relocated, so they
can shift (`src/game/locate.*`). Names are ours. Statements marked *measured*
come from experiments, *guess* means what it says; the rest is from the code.

## Time and numbers

- One step is four ticks of the 60 Hz timer: **15 steps per second**, whatever
  the drawing speed. All constants are per step; there is no time variable.
- 16-bit integers and fixed point throughout. Angles: 65536 = full circle.
- Two coordinate systems:
  - the *track*: position 0–39599 along the 2.5 miles (`$9ab0` = one lap,
    about 10 cm each) and distance from the inner side, times 16. All other
    cars live here only.
  - the *world*: flat x/y, two units per track unit. The player's car moves
    here (`$924b6`, `$924ba`) and is converted to the track each step, with
    the corners as quarter circles (`$8b970`).
- Speed `$924c2`: 256 = one track unit per step = 3.41 mph.
- `$931f4` is the random number generator.

## Who starts a step

Nothing in the game measures time to scale its motion. A step is requested by the
timer and carried out by a software interrupt; drawing runs in the main loop.

- `$9273c`, the 60 Hz timer (level 2): sound (`$92c24`), then counts four
  ticks in `$9af8e` and marks a step as due (`$9afa3` bit 0). If the one before is
  still due, it raises the software interrupt. `$9af94` counts ticks since then.
- `$94180`, the end of a picture: if four ticks have passed and a step is due, it
  raises the interrupt right away. It then waits for the vertical blank to swap (`$941ba`).
- `$893fa`, the software interrupt (level 1): adds one to `$9243e` and does the step.
- `$88d5e`, the main loop: waits until `$9243e` is not 0, copies the state
  with the interrupt masked, sets it to 0 and draws. A slow CPU therefore skips pictures,
  not steps.
- `$93ea8`, the vertical blank: swap, palette fades, mouse, turning wheels. Not the
  simulation.

*Measured*, 3600 frames from a savestate in a race with the throttle held: the player's
car and the other cars are the same after each of the 906 steps at CPU 1x, 4x, 8x and 16x.
The CPU's speed only changes when the picture of a step is ready:

| CPU | steps per picture | drawing, median | start of the step to the swap, mean |
|---|---:|---:|---:|
| 1x | 3.2 | 191 ms | |
| 4x | 1.05 | 53 ms | 39 ms (some pictures show a later step) |
| 8x | 1.00 | 34 ms | 42 ms |
| 16x | 1.00 | 26 ms | 34 ms |
| free, see below | 1.00 | 0 | 8.5 ms, the wait for the vertical blank |

About 18 ms of the drawing do not shrink with the CPU: the blitter keeps its real speed.
"Free" was an experiment, not in the port: from `$893fa` to `$8c6fc` and from `$88d66` to
`$941ba` CPU and blitter take no emulated time. The steps stayed the same there, too.
A step is about 8 300 instructions, the original's picture about 88 000.

## One step (`$89448`)

| Address | What |
|---|---|
| `$89554` | input to steering angle, throttle, brake |
| `$89804` | gravity on the banking, weight |
| `$898c6` | air: drag and downforce |
| `$899b8` | tires: temperature, pressure, wear, grip |
| `$8a430` | ground below each wheel, grass |
| `$8a664` | springs, load transfer, camber |
| `$8a9b8` | slip angles, wheel speeds |
| `$8ae42` | engine, gears, turbo, differential |
| `$8b024` | fuel, engine temperature, engine damage |
| `$8b18a` | forces of each tire, friction circle |
| `$8b6a8` | sum of forces, acceleration, movement |
| `$8b970` | walls |
| `$8be76` | camera from the car's attitude |
| `$8bef8` | lap clock, flags, messages |
| `$8c1da` | sounds of engine and the two nearest cars |
| `$a9932` | all other cars, collisions; then the replay's record |

`$9273a` selects the mode: bit 1 runs the replay instead (docs/replay.md),
bit 0 skips the physics. With `$af4e6` = 1 the computer drives the player's car
as well.

## Input

- Device `$926f2`: 1 keys and joystick, 3 mouse.
- **Steering** `$92452`, ±`$c80` (17.6°). Keys move the angle by a step per
  tick and let it return to the center; both step sizes shrink with
  the load on the front tires and with speed, so steering is slow at 200 mph.
- **Mouse** steering is not an angle: the mouse chooses a sideways *place* on the
  track and the game steers there, looking ahead further at higher speed.
- **Throttle** `$92708` and **brake** `$9270c`: 0–`$e000`, up `$4000`, down
  `$2000` per step, so a key press takes a quarter of a second to full throttle.
- **Cruise** `$92702` holds a speed by nudging the throttle.
- **Reverse** `$92706`: set in each step while keypad 2 is held without throttle or
  brake; the rear wheels then push backward with a constant force (`$8b446`),
  there is no reverse gear.
- **Screens** above the view: `$92716` is the item shown, 0–22 for F1–F10 and
  23–27 for the pit crew, which appears while `$9271a` bit 0 is set: standing in
  the pit box. Tables per item: next `$92406`, previous `$92422`, Return `$921ee`,
  `.` `$922ce`, `,` `$9233e`. The keys are in [keyboard.md](keyboard.md).
- A gamepad, joystick or wheel writes these variables directly
  (`src/game/controls.cpp`). Mouse and keys keep the game's own steering.
  Linear steering uses the whole lock. The curved response used for a stick
  is finer around the center and gives less lock as speed rises.

## The car

One rigid body with position, heading and yaw rate in the plane; pitch
and roll only move load between the wheels and tilt the camera. It is a real
four-wheel model, not a "speed and lane" one.

**Weight** `$926e8`: 7500 + fuel (`$92652`), 60 % on the rear axle. The banking
(angles `$9248a`, `$9248c`) turns gravity, 110 per step², into a push down the slope.

**Air**: drag grows with speed²; each wing setting (`$924ea`, `$924ee`)
adds drag and 4.5 times as much downforce on its axle, less when
the car slides sideways.

**Springs**: acceleration of the last step goes through a sprung, damped state per
direction; stiffness and front/rear distribution are garage settings. The results
are the four wheel loads (`$92678`–`$9267e`, never below zero) and each
wheel's camber.

**Slip**: each wheel's own velocity is the car's plus yaw rate × arm.
Its angle to the wheel (front: minus steering) is the slip angle. The sideways
force follows a table (`$8ccaa`) of 1.4° per entry:

| slip angle | 0° | 1.4° | 2.8° | 4.2° | 5.6° | 7° | 8.4° | 10–14° | 18° | 21° | from 25° |
|---|---|---|---|---|---|---|---|---|---|---|---|
| share of grip | 0 | .24 | .46 | .64 | .79 | .92 | .98 | 1 | .84 | .69 | .61 |

So a slide loses up to 39 % of the grip, which is why spins are hard to catch.

**Friction circle** (`$8cef2`): sideways and lengthwise force of a wheel are
combined; when the total is more than the tire can hold, both are scaled down.
Braking or accelerating in a turn costs cornering force. Punctured wheels
(`$92718` bits 0–3) just drag, and the car leans to that corner.

**Movement** (`$8b6a8`): the front forces are turned by the steering angle.
All forces divided by weight change the velocity; the torque

    852 × rear side force − 1278 × front side force + 676 × (left/right difference)

divided by weight changes the yaw rate `$924c8` (the arms' ratio is the 60:40
weight distribution). Below about 13 mph the yaw rate is averaged when it
changes sign, against jitter. Velocities lose 1–3 units per step so that a car
comes to rest.

*Measured*: the yaw rate follows angle × speed until the tires saturate, at about
22° per second and an angle of 500 at 187 mph.

## Tires

Four blocks of 36 bytes (`$9250a`, `$9252e`, `$92552`, `$92576`). Three
compounds (table `$923ae`) differ in wear, best temperature and grip.

- **Three temperatures** each: inner, middle, outer. Slip × force makes heat, every
  10 steps, spread by camber and pressure; neighbors exchange it; the wind
  cools, not below the air's temperature (`$924fe`).
- **Grip** falls away from the best temperature, and with wrong camber or pressure.
- **Pressure** rises with temperature, every 40 steps.
- **Wear** grows with the *square* of the temperature above the best.
  At zero the tire fails.
- On grass grip is × 0.4 and rolling costs more.

So the garage settings are real: wrong camber or pressure shows up as uneven
temperatures across the tire.

## Engine

- Revs follow the rear wheels × gear ratio, at most 250 per step; idle 1000. Four
  gears (`$9265e`), automatic, shifting at `$92668` and `$9266a`.
- Torque: `a·rpm² − b·rpm³`. Two sets of constants (`$8c760`, chosen
  by `$b4710`): shifting at 5750 or 4250, wear above 6000 or 4585.
- Turbo boost creeps to the chosen setting by 1/64 of the difference per step.
- The differential setting divides the force between the rear wheels.
- **Fuel**, once per second: revs × boost × load × mixture.
- **Temperature** `$9264c`: fuel burned against cooling by the wind. No
  slipstream was found.
- **Health** `$9264e`: falls with revs over the limit × fuel × temperature.
  Low values give a warning, zero stops the engine.

## Walls and damage

- The car's place across the track is compared with the limits for that stretch
  (`$92492` inner, `$92494` outer); pit walls are a list of line segments
  tested against the step's path (`$8d150`), so fast cars cannot jump through.
- `$8cf5a` pushes the car out, changes its velocity by the depth of
  penetration and turns it along the wall. The size of that push is the
  strength of the impact `$924b4`.
- With damage switched on (`$92720` bit 1): from 250, the wheel on the side that
  hit breaks; from 600, a set of wheels does (tables `$923c6`, `$923ce`).

## The other cars

Records of `$56` bytes in two linked lists: along the track
(`+$00` next, `+$44` the other direction) and by race order
(`+$36`, `+$4c`). `+$04` lap and position, `+$08` sideways × 16,
`+$0a` heading, `+$0c` speed, `+$0e` sideways speed, `+$10` turning,
`+$12` acceleration, `+$26` **the routine that drives it**, `+$2a` the car it
follows, `+$4a` retired. The player has a record as well, at `$ab364`.

They do not use the tire model. A driver routine returns a wanted sideways place;
`$a9bf4` moves the car there with limited sideways speed, and subtracts from
its speed for drag and for turning, scaled per car (`+$14`, `+$16`).

- `$a9dd0` racing: three lines around the track (tables
  `$ae398`, `$ae604`, `$ae870`; one entry per 128 units).
  Up to three cars ahead are checked: each lane gets a penalty from closing
  speed and distance (`$aa540`), lanes with a car alongside are closed
  (`$aa3f6`). The car takes its favorite lane if it is free, otherwise another, or
  brakes. Every car has its own strength (`+$22`).
- `$a9fd2` behind the pace car: keeps its distance to the car in front.
- `$aa040` pit stop: brakes to its box, waits a random time, rejoins.
- `$aa608` out of control: the tire table for a sideways slide, until it stops.
- `$aa37c` retired.

Only **four other cars** are driven per step (`$a9b5c`); between turns a car
keeps moving with the speeds it has, so each decides about twice a second. Cars out
of control are updated in every step.

Now and then a car in a corner loses control by itself (`$a9d84`: a random
number each 16th turn). Any car that is hit hard goes to `$aa608` too, which
is how pileups spread.

## Car against car (`$aa906`)

Cars are boxes, 40 track units long and `$270`/16 = 39 wide, in track coordinates.
The neighbors in the list are tested, also for passing through each other within
the step. A light touch swaps or shares the speeds; from a strength of `$a0`
both cars exchange momentum lengthwise and sideways, are turned according to where
they were hit, and the other car goes out of control. The player's car gets the
result converted back to its world velocity, some random shaking of view and
steering, and the wheel damage above.

`$b517c` is called for every hit with its strength: below 150 smoke and noise, below
400 more, above that also debris.

## Clock and race

- The lap clock counts hundredths: 6 or 7 per step (`$8bf1a`). At the line
  the step is divided by speed, so lap times are exact to the hundredth, up to
  2:59.99.
- Average speed: 90 000 000 / hundredths = mph × 100.
- `$893e0`: 0 practice, 1 qualifying, 2 race. Qualifying takes four laps after
  the warm-up and averages them.
- `$ae160` bit 0 is the green light; an accident starts a countdown (`$ae161`
  = 75 steps, 5 s) to the yellow. `$9271f` holds the flags for the display.

## Not read

Pit crew and garage screens, how the settings of the 32 rivals are chosen,
the code behind the messages, the sound synthesis.
