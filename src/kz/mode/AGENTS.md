# CKZ crouch takeoff

The crouched vertical takeoff bonus requires duck to have been held on the ground in the preceding movement tick. Substeps within the same tick and duck carried over from the air alone do not qualify. Preserve forced crouch, crouched hull and air-duck behavior, ordinary ground-prepared crouch jumps, NOPRE's separate height policy and map-provided jump physics. Check the 57 and 66 unit thresholds when changing this path.

# BHop Auto landings

Keep the profile grid for ordinary jump checks. At the first contiguous movement segment after a native landing, pass through the original held jump input before the engine can run ground movement. Use a real dry-ground contact, require the input on both sides of the seam, and clear the opportunity on a discontinuity. Keep native friction, takeoff velocity, map jump rules and perf classification. Check both grids, released input and repeated segment checks when changing this path.

# BHop Auto air acceleration

Use `sv_airaccelerate 1000` and `sv_air_max_wishspeed 30` for both BHop Auto profiles. Pass the engine's raw wishspeed through unchanged and scale only the acceleration coefficient so each target window gets one budget. Keep the engine's projected wishspeed limit and its native velocity application. Check 100 Hz across a world tick and 128 Hz across an input split when changing this path.

When estimating an air-step yaw between adjacent CS2 commands, use only the observed short arc. Sample at the start of the CSS100 window and at the end of the GO128 window. Clamp to the nearest known yaw if the sample falls outside the observed pair. Require stable movement axes and consecutive comparable turns. Keep native wish direction on direction changes, sharp turns, command gaps, teleports, pawn changes and server-driven angle changes. Do not change the player's view angles or the encoded commands. Keep the existing once-per-window air budget on both grids. Verify using ordinary client command data and actual movement before claiming Source 1 parity.

# BHop Auto ground movement

CSS100 follows measured SourceJump Normal ground settings (acceleration 5, friction 4, stopspeed 75). GO128 uses Valve ground defaults (5.5, 5.2, 80 and weapon acceleration). Both use the Shavit Normal static base runspeed of 260 for dry walking. Set the base speed before native gait modifiers. Preserve native friction, collision, slow walk, duck, water, ladder, spectator and jump checks. Scope the stopspeed override to the native friction call and replicate the profile value to the affected client alone. Match a straight run from rest, brake/release and both weapon-independent top speed and any profile-specific weapon acceleration before claiming full Source 1 equivalence.
