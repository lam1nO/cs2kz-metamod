# CKZ crouch takeoff

The crouched vertical takeoff bonus requires duck to have been held on the ground in the preceding movement tick. Substeps within the same tick and duck carried over from the air alone do not qualify. Preserve forced crouch, crouched hull and air-duck behavior, ordinary ground-prepared crouch jumps, NOPRE's separate height policy and map-provided jump physics. Check the 57 and 66 unit thresholds when changing this path.

# BHop Auto landings

Keep the profile grid for ordinary jump checks. At the first contiguous movement segment after a native landing, pass through the original held jump input before the engine can run ground movement. Use a real dry-ground contact, require the input on both sides of the seam, and clear the opportunity on a discontinuity. Keep native friction, takeoff velocity, map jump rules and perf classification. Check both grids, released input and repeated segment checks when changing this path.

# BHop Auto air acceleration

Use `sv_airaccelerate 1000` and `sv_air_max_wishspeed 30` for both BHop Auto profiles. Pass the engine's raw wishspeed through unchanged and scale only the acceleration coefficient so each target window gets one budget. Keep the engine's projected wishspeed limit and its native velocity application. Check 100 Hz across a world tick and 128 Hz across an input split when changing this path.
