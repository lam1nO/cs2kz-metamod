# CKZ crouch takeoff

The crouched vertical takeoff bonus requires duck to have been held on the ground in the preceding movement tick. Substeps within the same tick and duck carried over from the air alone do not qualify. Preserve forced crouch, crouched hull and air-duck behavior, ordinary ground-prepared crouch jumps, NOPRE's separate height policy and map-provided jump physics. Check the 57 and 66 unit thresholds when changing this path.

# BHop Auto landings

Keep the profile grid for ordinary jump checks. At the first contiguous movement segment after a native landing, pass through the original held jump input before the engine can run ground movement. Use a real dry-ground contact, require the input on both sides of the seam, and clear the opportunity on a discontinuity. Keep native friction, takeoff velocity, map jump rules and perf classification. Check both grids, released input and repeated segment checks when changing this path.

# BHop Auto air acceleration

Use `sv_airaccelerate 1000` and `sv_air_max_wishspeed 30` for both BHop Auto profiles. Pass the engine's raw wishspeed through unchanged and scale only the acceleration coefficient so each target window gets one budget. Keep the engine's projected wishspeed limit and its native velocity application. Check 100 Hz across a world tick and 128 Hz across an input split when changing this path.

When estimating an air-step yaw between adjacent CS2 commands, use only the observed short arc. Sample at the start of the CSS100 window and at the end of the GO128 window. Clamp to the nearest known yaw if the sample falls outside the observed pair. Require stable movement axes and consecutive comparable turns. Keep native wish direction on direction changes, sharp turns, command gaps, teleports, pawn changes and server-driven angle changes. Do not change the player's view angles or the encoded commands. Keep the existing once-per-window air budget on both grids. Verify using ordinary client command data and actual movement before claiming Source 1 parity.

# BHop Auto ground movement

CSS100 follows measured SourceJump Normal ground settings (acceleration 5, friction 4, stopspeed 75). GO128 uses Valve ground defaults (5.5, 5.2, 80 and weapon acceleration). Both use the Shavit Normal static base runspeed of 260 for dry walking. Set the base speed before native gait modifiers. Preserve native friction, collision, slow walk, duck, water, ladder, spectator and jump checks. Scope the stopspeed override to the native friction call and replicate the profile value to the affected client alone. Match a straight run from rest, brake/release and both weapon-independent top speed and any profile-specific weapon acceleration before claiming full Source 1 equivalence.

# BHop Auto RNGFix

Keep all five BHop RNGFix policies inside the mode, using the existing KZ movement and trigger hooks. Require actual walkable hull support before rewinding an edge. Keep native categorize, jump input and perf classification. Downhill gain requires a collisionless landing and stable base velocity, with engine Z preserved. Share the plain map trigger registry between protected sweeps, point updates and native callbacks. Keep a contact open while the pawn still has confirmed walkable support through the same trigger. On a genuine exit, allow a later native entrance even during the same server tick. Keep Mapping API and timer callbacks on their original path. Stop sweeping the previous path on a real map teleport or velocity change. Telehop requires a plain trigger_teleport in the same movement step with stable owner, destination, velocity and carry. Preserve deliberate teleports, the existing contact registry and replay bots. Surf stair sliding belongs to surf.

Use an individual hull/trigger clip after the broad phase for protected RNGFix sweeps. Keep native trigger_push outside the general KZ trigger registry. Remember ended contacts by full trigger and pawn handles through the current server tick to prevent synthetic re-entry. Leave physical re-entry native and clear this history on a map teleport. Synthetic push contacts are BHop landing-gap only. Honor engine filters, disabled state, one-shot and start-only behavior. When a synthetic native push writes only the pawn absolute velocity inside ProcessMovement, transfer its delta to the active move before commit. Leave the native trigger callback and one-shot removal in charge. Keep the existing move velocity when the map or native carry already supplies the effect. At landing, record a candidate without calling the push. Let real overlap deliver all native callbacks. Dispatch a single native push only after a real takeoff leaves the same confirmed ground gap unvisited. Preserve real overlap pushes and explicit map velocity. Stop dispatch after entity removal or a map discontinuity.

# BHop player settings
An active run can change tickrate only through two selections of the same rate in the active CS2Menus picker. Bind the confirmation to the exact timer start and menu session. Give the second-E instruction on screen and clear it on close or expiry. Keep Tickrate independently configurable in the shared HUD editor. SSJ is chat-only under Sound and chat → Messages. Preserve existing chat opt-ins and the blue SSJ prefix. Jumpstats, its jump leaderboards and KZ jump badges are unavailable in BHop. Run timing, SSJ and run replays remain available.

Apply every HUD editor row's visibility on its first render. Installed Workshop layouts can start with different hidden rows. Check the live BHop list in RU and EN with a published client package.

Match the BHop SSJ chat reference field order and precision. Use blue SSJ, SN and time, muted speed and FJT, green jump and SPJ, and use the SSJ palette for G and SS. Measure FJT and T on the timer's simulation clock at takeoff, including signed FJT for takeoff before a valid airborne start-zone exit.
