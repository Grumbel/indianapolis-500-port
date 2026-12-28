# Playing in a headset (`--vr`)

    indy89 --vr DISK

The same switch is in the port's menu once the game is running: Graphics,
VR Headset, with on, off and auto. On starts the session and off ends it.
Auto starts it too and follows the headset. Taken off, the window goes back
to the ordinary picture. Put back on, the picture returns to the headset.
The game continues in the window either way. The choice is for this run and
is not kept.

Needs a program built with the OpenXR loader (CMake says `OpenXR (--vr): ON`; the Nix
packages have it) and a running OpenXR runtime with OpenGL: SteamVR, Monado,
WiVRn. On Linux the window has to use X11 (GLX), or EGL with Monado and WiVRn;
on Windows it uses WGL.

Controls are the same as without a headset; a gamepad works without the window
having the focus, the keyboard does not. The controllers of the headset are not used.

- **Forward** is where the runtime says, and so is the driver's place. Nothing is recentered at the
  start. Recentering in SteamVR works, and there is Ctrl+R, a press on the right stick, or
  Graphics in the menu: the driver's place is where the head is then. Auto recenters
  only while the headset is on.
- **Cockpit**: 3D, or the original's flat picture (Graphics).
- **Screen distance**, 40 cm to 2 m, 70 cm at first (Graphics): of the lap information and
  messages, and of the flat cockpit.
- **Mirrors**, with the 3D cockpit (Graphics, also for the window): "real reflection" is flat glass, turned to the driver
  as in a real car. It shows a narrow part of what is behind, about 16° wide, in its real size and
  depth, with the car's rear wheels, and another part when the head moves.
  Set "Own car in reflections" to "hidden" for an unobstructed view in both eyes. "Wide picture" is
  the same picture for both eyes on the glass, 55° wide in each mirror. With "Mirrors: original"
  it is the game's own picture instead.
- **Horizon**: tilts with the car (the banking is 9°), or stays level (Graphics), which some
  stomachs prefer.

## What is seen

- The field of view is the headset's. "Field of view" in the menu applies to the window only.
- The track around the driver, from the same model as in the window
  (docs/graphics.md), once for each eye from its own place. Nothing in it is a flat trick,
  except the clouds and the pit crews, so depth is right at any distance. One meter is 19.685 units
  of the game; the distance of the eyes is the headset's.
- The player's car around the driver (`own_car` in `src/game/car_model.cpp`): the model of the other
  cars in the player's colors, with an opened cockpit, whose inside is made up. The instruments are
  the original's picture on a panel, so they work; the mirrors show the scene
  behind, for each eye if they are in stereo; the front wheels steer. It is fixed to the seat and casts a shadow.
- Lap information and messages: a flat picture in front of the seat, in the directions where the
  original has them. With the flat cockpit it is the whole screen, transparent where the 3D view is.
- Menus and everything without a 3D view: the screen, 2.4 m wide at 2 m.
- The window shows the middle of the left eye's picture. Auto draws the
  ordinary picture there while the headset is off, field of view included.
- The driver has no body, and there is no steering wheel. The original does not show one either.

## How

- `gl::Vr` (`src/gl/vr.cpp`) is the session: finds the window's GLX or EGL context,
  waits for the headset, gives the eyes relative to the seat (`gl::Eye`), copies
  the finished pictures to the headset's.
- `gl::Renderer::prepare` uploads what one moment needs, `draw_eye` draws it for one eye.
- Stereo mirrors: `reflection` in `src/gl/view.hpp` puts the eye's mirror image behind the glass, which
  is then a window to look through. That is two more small pictures of the scene for each eye.
- **Pace**: the emulated machine keeps its 60 frames per second by the clock. The headset
  gets as many pictures as fit before the next frame (`vr_pace` in `src/main.cpp`), each
  with the cars and camera interpolated for its moment. A slow headset or computer costs
  pictures, not the game's speed.
- If the headset goes to sleep, the game goes on in the window. On SteamVR,
  auto follows the proximity sensor, read by a side process so the OpenXR
  session stays the only client in the game. The sensor is trusted after it
  has once read as covered. A headset without one follows standby, the
  runtime's own idle timeout. Other runtimes use the presence extension
  (`XR_EXT_user_presence`) when they have it, and otherwise whether the
  session is still showing the picture.
- SteamVR loads libuuid, libGL, libEGL and libvulkan by name and does not know
  Nix's paths. They are loaded before OpenXR starts, from the program's RUNPATH.

## Testing without a headset

- `vrshot FILE YAW PITCH ROLL` in a script (`src/script.hpp`) writes the pictures of both
  eyes; works with `--headless --opengl`.
- The whole session with Monado's simulated headset and no display (its standard input must be a pipe):

      sleep 1000 | XRT_COMPOSITOR_NULL=1 monado-service &
      SDL_VIDEODRIVER=offscreen XR_RUNTIME_JSON=.../share/openxr/1/openxr_monado.json indy89 --vr DISK

  Done with Monado 25.1 for EGL and GLX (Xvfb): the race runs at full speed,
  clean exit. SteamVR has been used with a Quest through ALVR.
