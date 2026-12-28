# The keyboard

What the Amiga game does with each key, read from the `[a2]` code. Addresses are
those of the running game in the 1 MB machine of this port. The manual's names
for the screens are marked as such; the item numbers are from the code.

## How a key arrives

The level 2 interrupt reads CIA-A's serial register `$bfec01` at `$9273e`.
`eori.b #$fe` and `ror.l #1` turn the byte into the raw key code in bits 6–0.
Bit 31 set means the key went down. Two codes are rewritten before they are
stored:

| Raw code | Becomes |
|---|---|
| `$43` keypad Enter | `$44` Return |
| `$4c`–`$4f` cursor up, down, right, left | keypad 8, 2, 6, 4, from the four bytes at `$927ce` |

Each raw code has a byte in the matrix at `$929ea`. Down stores `$81`: bit 0
stays set while the key is held, bit 7 marks one new press. Up clears bit 0.
`$92b00` bit 0 says that some bit 7 is set.

Once per step, `$8c6b4` walks the list of raw codes at `$923d6`. The first one
with bit 7 set is consumed and the longword at `$92162` plus four times its
place in that list is called. The raw code is in `d0`. Keys that are not in
the list are only seen by the hold tests below.

Steering, the pedals and cruise are those hold tests, in the driving step at
`$89554`. They read bit 0. Pressing one of them stores 1 in the device at
`$926f2`, which leaves mouse steering.

A second table, 128 bytes after the matrix, holds the ASCII of each key.
`$928da` returns the next one, for the question typed at the start: characters
into a 15-byte line, `$08` deletes, `$0d` accepts (`$b41f2`).

## Driving

Hold the key. Keypad 5 is the brake. The down cursor is keypad 2, which is reverse.

| Key | |
|---|---|
| Keypad 8, cursor up | throttle `$92708` |
| `N` | throttle |
| Keypad 5 | brake `$9270c` |
| `B` | brake |
| Keypad 4, cursor left | steering left, added to `$92452` |
| Keypad 6, cursor right | steering right |
| Keypad 2, cursor down | reverse `$92706`, while throttle and brake are 0 and the engine is running |
| `C` | cruise `$92702` |

Full pedal is `$e000`. While the key is held the value rises by `$4000` a
step and then falls by `$2000`; released, it only falls. The same numbers are
in [simulation.md](simulation.md). Steering is capped at `±$c80` and eases
back to the center when the key is up.

`C` copies the current speed into `$92702` on the step it starts, then adds
`$28` to that target on every step it stays down. Throttle, brake and reverse
clear it. The step after it changes shows a message (`$b1126` with `$10` or
`$08`).

The right mouse button is read with the throttle keys and the left button with
the brake (`$92afe` bits 0 and 1, from `$dff016` bit 10 and CIA-A `$bfe001`
bit 6). Pulling the mouse back also sets reverse, when the device is already
the mouse.

## While driving or in the pits

These are presses, from the list at `$923d6`.

`1` to `9` store the turbo at `$92710`: `$bfff` for `1`, then `$800` more for
each key, so `9` is `$ffff` (`$8ebfa`).

The anti-roll bars step by `$380`. The front word is `$926c8` and the rear is
`$926d6`. `$400` is the soft end and `$2000` the stiff end; a press at the end
does nothing. `$8ec70` then rebuilds the stiffness totals.

| Key | |
|---|---|
| `-` | soften the front bar |
| `=` | stiffen the front bar |
| `[` | soften the rear bar |
| `]` | stiffen the rear bar |

`F1`–`F10` select the screen. The ten bytes at `$923fa` are the first item of
each, written to `$92716`:

| Key | Item | Manual's name |
|---|---|---|
| F1 | 0 | lap info |
| F2 | 1 | standings |
| F3 | 2 | fuel |
| F4 | 3 | wings |
| F5 | 5 | rubber |
| F6 | 9 | stagger |
| F7 | 10 | pressures |
| F8 | 14 | shocks |
| F9 | 18 | cambers |
| F10 | 22 | gears |

Items 23–27 are the pit crew, shown in the pit box. Space and Tab move to the
next item in the byte table at `$92406`; Backspace, and Tab with either Shift
held, move to the previous item (`$92422`). The highlight stays inside the
current screen. Return calls the longword for that item at `$921ee`. `,` calls
`$9233e` and `.` calls `$922ce`: the lower and raise routines, which on the
lap and standings screens scroll the list.

Return, `,` and `.` are refused in some sessions (`$8edda`, item index times
4 in `d1`, mode in `$893e0`):

| | |
|---|---|
| Items 0 and 1 | always |
| Practice (`$893e0` = 0) | every item |
| Qualifying, in the pit box (`$9271a` bit 0) | every item |
| A race, in the pit box | items 0–13 and the pit crew (23 on); items 14–22 stay as they are |
| Anywhere else | items 0 and 1 |

`P` toggles bit 0 of `$9273a`, which skips the physics. Esc sets bit 0 of
`$9273b`. The loop at `$88d52` leaves the track when that bit is set. In the
pause and replay menus, Esc cancels the menu instead (`$b34de`).

`R` with Ctrl held runs `$8c7ec`, which puts the car back at the start of the
event. `S` and `J` are in the list; their handlers return at once.

## Menus

`$b34de` waits for a choice. The same keys move the highlight, because the
cursor keys have already become keypad 8 and 2.

| Key | |
|---|---|
| Keypad 8, cursor up, Backspace, Shift+Tab | previous line |
| Keypad 2, cursor down, Space, Tab | next line |
| Return, keypad Enter | select. Either mouse button does this too |
| Esc | leave, and the choice is cleared |
| `P` | toggles the physics pause. Turning it on stores `$01` in the replay's `$af392` |

A mouse push past `$32` counts as down, past `-$32` as up (`$92af2`).

## The instant replay

Bit 1 of `$9273a` runs `$afa5c` and skips `$8c6b4`, so the replay reads the
matrix itself at `$b02b8`. `$af395` is the view and `$af392` the motion:
bit 0 pause, bit 1 one record, bit 2 four records, bit 3 backward
([replay.md](replay.md)).

| Key | |
|---|---|
| Space, Tab, keypad 2, cursor down | next view |
| Backspace, Shift+Tab, keypad 8, cursor up | previous view |
| `.`, keypad 6, cursor right, right mouse button | forward. While `P` is pausing, one record; otherwise four |
| `,`, keypad 4, cursor left, left mouse button | the same, backward |
| `P` | pause the replay, and toggle the physics pause |
| Esc | the Esc handler, which leaves |

The joystick and a large mouse movement change the view as well.

## On this port

Keys in `src/keymap.hpp` are sent on as the Amiga codes above. A few are taken
by the port and do not reach the game:

| Key | |
|---|---|
| F12 | the port's menu. While it is open, nothing is forwarded |
| F11, Alt+Return | full screen |
| Alt+G | the original picture or the OpenGL view |
| Ctrl+R with a headset | the headset's present position becomes the driver's, and the key stops there. Auto does this only while the headset is on. Otherwise Ctrl+R reaches the game as its restart |
