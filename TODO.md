# TODO

- CPU timing is approximate: no chip bus contention, no exact prefetch timing.
- Disk writes are decoded only if the sync marks are word aligned (the game's are).
- Joystick, the sound's fidelity and a full race have not been checked against a real Amiga.
- Dumps that boot through other AmigaOS calls (see README).
- OpenGL: the cockpit is still low resolution; menus are still 4:3 in wide windows; skip the
  original's drawing to save CPU time.
- Later: native code.
