# Time and interpolation

## Terms

| Term | Meaning |
|---|---|
| Tick | One step of game simulation, at the game's own rate |
| Frame | What the game records during a tick: views, draws, transforms ([rendering.md](rendering.md)) |
| Presented frame | One image shown on the display. There can be zero, one or many per tick. |
| Tick rate | Ticks per second, as a rational number: 60000/1001 for NTSC 59.94 Hz, 30000/1001, 50/1, and so on |
| Alpha | Where a presented frame sits between the previous and current tick, from 0 to 1 |

Simulation runs only on ticks. Presentation only samples the two latest frames. Nothing the simulation computes depends on the display rate.

## Loop modes

Decompiled games own their main loops, and they wait for vertical blank in many places: the main loop, load screens, error screens, memory-card prompts. sonarlib supports two ways to hand control to the runtime.

**Game-thread mode** is the default for source ports. The game's own `main` runs on the game thread unchanged. The port replaces the wait that ends the game's frame, in the kit that owns the frame wait (`JFWDisplay` in `kits/jsys`, HSD's video code in `kits/hsd`) or the game's own loop, with `sl_tick_wait`. That call does three things:

1. submits the frame recorded so far;
2. blocks until the next tick is due;
3. starts the next tick's input partition.

Every nested wait loop in the game works without change. Other waits for vertical blank wait on the retrace clock instead (below).

**Callback mode** suits games and rewrites whose loop is easy to invert. `sl_runtime_run` owns the main thread's loop and calls three callbacks in time order:

1. `pump(now)` reports the backend's input before anything due by `now` begins, so every live input partition is exact at any presentation rate;
2. `tick()` simulates one tick;
3. `present(alpha)` draws an image between the two latest frames.

`present_rate` paces images on its own event times, independent of the tick rate. When it is zero, the loop presents once after each tick at alpha 1. An uncapped loop presents as fast as it can, so only real time allows it: virtual time moves only to deadlines, and an uncapped loop has none. With a window, the window's pacing (below) paces the images instead: each waits in `sl_window_frame_begin`, the ticks due by the time it returns begin, and `present` draws at alpha for that time, so alpha matches when the image is shown. With the window bound and interpolation off (Presentation and pacing, below), the loop presents once after each tick at alpha 1 instead, and at the window's pacing at alpha 1 while the runtime is paused or the overlay is shown. In deterministic mode the loop would wait for images on the host between virtual waits, so this too is real time only; a deterministic window runs in game-thread mode, paced (Paced runs, below). The example in `examples/tick30` simulates at 30 Hz in this mode, and the frame-rate sweep runs it at every presentation rate.

## The tick clock

`sl_clock` is a fixed-rate accumulator over a rational tick rate. It holds exact integer time, so no error builds up over long sessions.

- **Rate changes at runtime.** A game may change its tick rate as it runs: Animal Crossing's `SetGameFrame(n)` sets n retraces per tick, although the game only ever sets 1. The port turns such a call into `sl_clock_set_rate` at a tick boundary, as a whole number of retraces per tick. The change takes effect on the next tick, and interpolation across the change uses tick timestamps, so it stays correct.
- **Variable-rate games.** Games that measure elapsed time each tick run in variable mode. The clock reports real elapsed time, clamped, and frames carry their own timestamps.
- **Catch-up limit.** After a stall, the runtime runs at most N ticks back to back (default 4). Beyond that, simulation time slows rather than spiraling.
- **Pause.** On focus loss, the port chooses whether to pause; the console never had to. Paused time is excluded from simulation time.
- **Console rate.** In the Exact tier, ports use the console's video rate (59.94 Hz, or 50 Hz for PAL). That keeps audio-synchronized content, such as streamed music cues and video, aligned. A port may offer a 60 Hz option at the Liberty tier.

## The retrace clock

The console raised a retrace interrupt at the video rate, and games run code on it apart from their frame loop. Animal Crossing's pad manager runs its own loop on `VIWaitForRetrace`: it reads the pads every retrace, accumulates button edges between game frames, and counts rumble per retrace. sonarlib keeps a virtual retrace clock beside the tick clock:

- Retraces fall at the console video rate. A tick spans a whole number of them: one in Animal Crossing, two in a 30 Hz game.
- Only the frame wait maps to `sl_tick_wait`. Other `VIWaitForRetrace` sites call `sl_retrace_wait`, and retrace callbacks run on retraces.
- `kits/vi` gives a port the SDK's retrace interrupt ([decisions.md](decisions.md) D44). The glue defines `VIWaitForRetrace` on `sl_vi_wait_for_retrace`, which is `sl_retrace_wait`. The kit's runtime retrace callback does what the console's interrupt did (`vi.c:165-216`): the count goes up, the game's pre-retrace callback runs, the frame buffer and black flushed since the last retrace take effect, then the post-retrace callback runs and waiting threads wake. With os the callback runs in interrupt context, so the game's VI callbacks may call only non-blocking functions. `VIGetRetraceCount` is the runtime's retrace count, which `sl_runtime_start` begins at 1 and `sl_vi_init`, unlike `VIInit`, does not reset: there is one retrace clock.
- In deterministic mode, retraces are virtual: exactly as many per tick as the rate says, independent of wall time. With `os`, retraces and ticks go on, one retrace at a time, while the tick thread waits in `os` and no game thread can run ([platform.md](platform.md), Deterministic mode), as the console's did while its CPU idled.
- In normal mode, retraces keep their wall time. With `os`, while the tick thread waits in `os`, on a queue, a sleep or the like, the runtime's own thread fires each retrace at its deadline and begins each tick as it falls due, whatever the other game threads do, as the console's video interrupt came whatever its CPU did. A boot whose main thread waits on a queue for the retrace's messages, as Animal Crossing's does, runs in real time. The tick boundary's work runs holding the CPU, as the tick thread runs it holding its token.

## Paced runs

A deterministic run moves virtual time to each deadline at once, as fast as the host runs the game. A window shows the run at the game's speed by pacing it (`sl_runtime_desc.paced`). The run keeps a schedule on the host clock: virtual time *t* falls at host time *t* + offset, the offset taken when the runtime starts.

- **The wait.** Before virtual time moves to a deadline, the thread moving it sleeps until the host reaches the deadline's time. It sleeps without the runtime's lock and before it holds the CPU, so the main thread's alpha, pause and queries never wait for it. A game thread keeps its CPU token meanwhile, so the game's other threads run when they would have, and the game sees only a slower host.
- **The clocks may change.** A sleep lasts at most one retrace period, then the wait checks the clocks again, as another thread may have paused or changed the rate. The runtime's own thread, moving time while the tick thread waits in `os`, sleeps the same way, then checks again that no game thread can run.
- **The same run.** Virtual time still moves only to deadlines, so a paced run is the unpaced one, tick for tick and retrace for retrace: its frames, sound, read completions and input partitions alike. Only when each happens on the host changes.
- **Late.** The schedule follows the limiter's rule (below). A jump up to one retrace period late comes at once and keeps the schedule, so the run makes up a short stall. A jump more than one period late moves the schedule to it, the offset becoming host now minus the deadline, so the run goes on at the game's speed from there instead of hurrying through the time it missed.
- **Pause.** Resuming sets the schedule again from now.

A window's frames are timed on the runtime's clock (`sl_window_frame_begin`, below), so alpha places each image between ticks by the time it is shown.

## Input timing

The `input` module timestamps every device event on the main thread. Each tick has a deadline: its scheduled start time. Input partitioning works as follows:

- Events up to the deadline belong to that tick. Later events wait for the next tick.
- Polled state, as when a game reads its pad once per tick, is sampled as of the deadline.

- Retraces have deadlines too. Code that reads the pads every retrace sees each event in the retrace it fell in, so edges between game frames are kept.
- The window's pump drains the platform's queue only near the next deadline, the earlier of the next tick's and the next retrace's ([platform.md](platform.md#windows-and-displays), When a pump drains). The last pump before a deadline drains, so the partition gets every event delivered by then; a game-thread port that pumps at each present drains about once a tick at 1000 fps, not sixteen times.

As a result, the same physical input sequence produces the same ticks at any display rate. The frame-rate sweep tests check this.

## Presentation and pacing

The presenter runs on the main thread. For each presented frame it:

1. picks a presentation time;
2. computes alpha, the presentation time's place between the current tick's start and its deadline;
3. renders.

| Mode | Shows | Added latency | Use |
|---|---|---|---|
| Off | The latest frame, presented when it arrives | None | Native-rate play, and latency-sensitive games such as competitive Melee |
| Interpolated | A blend of the previous and current frames | Up to one tick, half a tick on average | Any display rate above the tick rate |
| Capped | Interpolated, limited to a target rate | As above | Battery and thermal limits |

Each port chooses its default mode. One tick of latency is 17 ms at 60 Hz, 33 ms at 30 Hz and 50 ms at 20 Hz, so a port weighs smoothness against response for its own game. Until a port asks for another default, every port starts Interpolated.

The player turns interpolation off with `sonar.video.interpolation`, which `sl_window_settings_bind` registers with the window's other video settings and applies to the bound window at its next presented frame. It changes what is shown, never what is simulated, so a recording does not hold it and a replay may set it. With it off:

- `sl_window_frame_begin` waits, before the limiter, until the render module has submitted a frame newer than the last one `sl_render_present` resolved, so each frame is presented once, at the limiter's next slot. The render module tells the window system each submitted serial, each resolved serial and each tick that ended without a frame.
- The wait ends sooner when a tick ends with no frame submitted in it, as in a load or a stall: the held frame is presented again, once for each such tick. It ends after at most 100 ms on the host clock, so the window still pumps when no tick ends, as when the game's thread waits on the main thread.
- It does not wait while the runtime is paused, stopped or not running, on the runtime's tick thread, with no render module running, or while the overlay is shown. With the overlay open the window presents at its pacing, so the overlay responds, with the game's held frame under it.
- `sl_window_alpha` gives 1, where it gives `sl_clock_alpha`'s value while the window interpolates: the alpha for a game-thread port to resolve and present at.
- A display faster than the game shows each image until the next, as the console's did.

| Pacing | Behavior |
|---|---|
| VSync | FIFO present. Falls back to mailbox, then immediate, plus the limiter at the refresh rate. |
| Mailbox | Low-latency vsync. Falls back to FIFO plus the limiter where the driver lacks it, then to immediate plus the limiter. |
| Immediate | Present without waiting, with tearing allowed. Falls back to mailbox, then FIFO. |
| Limiter | Sleep to a target interval, on Linux to the deadline itself, elsewhere with a short spin at its end: the window's frame limit, or the refresh rate. Presents immediate where the driver has it. Works with variable refresh rate displays. |

Each window has its own pacing (`sl_window_set_pacing`). Its plan, the swap mode and the limiter's rate, is rebuilt when the pacing, the window's display or that display's refresh rate changes. An unknown refresh rate counts as 60 Hz.

The limiter schedules frame *n* at anchor + *n* periods with exact rate arithmetic, so its average rate does not drift. A frame up to one period late begins at once and keeps the schedule; a frame more than one period late starts a new schedule instead of rushing frames out to catch up. A change of rate starts a new schedule too.

A frame that showed nothing, a minimized window's or one whose present failed, waited for no swap. The next frame then begins no sooner than one refresh period after it began, under a faster limiter too, so such frames run at the display's rate at most instead of spinning a core. A swapchain whose presents keep failing, as once the GPU device is lost, reports it once in the log and then tries again only once in 64 frames, which show nothing; the game runs on, paced, until it is closed or a present works again. The GPU device logs the first few failures of a call failing in a row, then nothing more until one succeeds. Getting the picture back after a lost device, a new device, is not done.

`sl_window_frame_begin` applies pending frame-scope settings, then, with interpolation off, waits for a frame (above), then waits for the limiter and returns the frame's time on the runtime's clock, for alpha: the host's in real time or with no runtime running, the host's less the schedule's offset in a paced run, and the runtime's own time in an unpaced deterministic run. `sl_window_present` presents and records the frame. The pacer owns no loop and computes no alpha, and the present step is an interface the render module's swapchains implement in M2; until then a window presents its software surface.

The runtime records each presented frame's CPU time, GPU time, present interval, limiter wait and alpha, for the latest 256 frames per window (`sl_window_frame_records`). CPU time runs from the frame's start to its submission. GPU time is 0 until the render module's timestamp queries (M2). The overlay and the tests both read these records.

## Interpolation

### Model

Each tick's frame keeps the identity of everything that moves. When rendering a presented frame, the renderer matches items between the previous and current frames by identity, then blends them at alpha:

| Item | Blend |
|---|---|
| Object transforms | Decomposed. Rotation is slerped, scale and translation are lerped. Decomposition avoids the flattening ("paper") artifact that component-wise matrix lerp causes under large rotations. A transform may request component lerp instead. The rotation's blend gives the same bits on every host and on the GPU (M6 step 16e): once a pair, on the CPU, the path, the angle by a fixed arccosine and its sine's reciprocal; at each present, the two sines by a fixed polynomial, or `nlerp`'s normalizing by a reciprocal square root from an integer guess and three Newton steps, in adds and multiplies only (`math.hpp`, `slerp_pair` and `slerp_at`). A transform scaled to nothing on all three axes has no orientation, so its pair blends from the other side's rotation, and no turn is read between them: an object that grows from nothing or shrinks to it keeps the one orientation it shows (`blend_rotation`, M6 step 17g). |
| Cameras | View decomposed as above. Projection parameters are lerped. |
| Per-draw parameters | Colors, fog, light parameters lerped. Texture-matrix translation lerped by the shortest path modulo the wrap period, so scrolling textures do not run backward when they wrap. Today: the draw color, the combiner registers and konst colors, the fog values, the indirect matrices and the lighting channels' ambient and material colors. Texture matrices and lights blend as the transforms they are; a light's color and coefficients are not blended yet. A texture matrix that gives its generator's last coordinates, where every texture sampled at them repeats in an axis, blends its translation in that axis the short way: from the previous one moved by the whole repeats nearest the change, a repeat of 1, or 2 where a texture is mirrored (M6 step 17g, [render.h](../include/sonar/render.h), `sl_draw_desc.texture_xforms`). |
| Immediate and CPU-deformed vertices | Both streams are uploaded once per tick. The vertex shader lerps positions when identity and vertex count match. Today: frame meshes (`sl_frame_mesh`) match by id when their vertex count, stride and attributes agree, and snap as transforms do; the resolved frame has each match's previous mesh. The GPU sink's vertex shader lerps a matched frame mesh's positions from the previous frame's vertices; other attributes are the current frame's. |
| Particles | Per-particle identity from the particle kit (emitter plus particle index). Unmatched particles appear without blending. Today: a particle set (`sl_frame_particles`) matches by id as frame meshes do, whatever its count, and each particle by its own id within it. The GPU sink's vertex shader expands each particle into a quad facing the view and blends its position, size and color, and its rotation by the shortest path. |
| 2D layer items | Position, scale and color, when the item has an identity |

A draw takes its identity from its first transform: the nth draw of a transform matches the nth draw of the transform it blends from, when both draw the same range of the same mesh in the same material. If the transform snaps, so do its draws' parameters. Integer values are lerped and rounded to the nearest. A value that cannot be blended is taken from the current frame: a fog coefficient that is not finite, fog B with another shift, an indirect matrix with another scale, or combiner parameters that only one of the two draws has. The resolved frame flags each draw whose values were blended (`sl_resolved_frame.draw_blends`). The GPU sink takes a flagged draw out of its batch and draws it alone with its own uniforms.

The draws of an instance with an id (`sl_frame_instance`, [rendering.md](rendering.md), Retained models) take their identity from the instance and the section instead: each matches the previous frame's draw of the same instance id, model and section, whatever order the instances were recorded in, when both draw the same range of the same mesh in the same material, and snaps when its first transform snaps. They are left out of matching through transforms, so a draw's place among its first transform's draws counts only plain draws and draws of instances without an id, which match as plain draws do. An id given to more than one instance in a frame matches nothing in it or in the next frame, and `sl_xform_forget(owner)` stops the owner's instances matching.

A transform's normal matrix (`sl_xform_set_normal`, [rendering.md](rendering.md), Retained models) blends element by element when the transform blends and both frames set one, and is otherwise the current frame's, or the transform's own presented matrix where the current frame sets none. It has no identity of its own: it matches, snaps and cuts with its transform.

At alpha = 1 the presented frame is bit-identical to the frame rendered without interpolation. The `sweep_scene` test checks this at every rate.

A frame's time is the latest tick's simulation time at its submit, not at its begin: a frame belongs to the tick in progress when it reaches the presenter. A frame begun in one tick and submitted in the next, as a game that begins its frame before waiting for the retrace submits it, is the next tick's, and blends.

The two latest frames are the previous tick's and the current tick's only while each tick submits one. Once a tick has begun since the latest frame's submit, such as during a load or a stall, the presenter holds that frame at alpha 1 until the next one arrives. Blending would show the last tick's step again on every tick of the wait, moving everything backward and forward.

### Identity

Identity is a 64-bit key made of an owner and an ordinal. It comes from three sources, in order of precision.

1. **Explicit, from kits.** A kit knows the persistent objects in its middleware:
   - J3D: model and joint index;
   - HSD: JObj;
   - JPA: emitter and particle index;
   - camera objects.

   The kit tags transforms with them. This is the main path, and it is game-agnostic.
2. **Owner and ordinal, from one hook per game.** The port marks object draw boundaries where the game dispatches drawing:
   - Twilight Princess: the actor draw iterator;
   - Melee: the GObj render loop;
   - Animal Crossing: `Actor_draw`.

   Everything drawn inside a boundary takes the owner's identity plus its ordinal within that owner's draws: a transform, a frame mesh or an instance recorded there with id 0 gets `SL_ID(owner, n)`, each of the three counting its own n from 0. This covers game seam files and transitional GX front-end draws. Animal Crossing uses the Zelda64 engine's matrix stack and display-list macros (`Matrix_push`, `OPEN_DISP`), so this is the same scheme Ship of Harkinian and Zelda64Recomp use.

   `kits/emu64` reads owner markers in the frame's display lists, and in M6 ([steps/m6-6g.md](steps/m6-6g.md)) Animal Crossing's port writes them at `Actor_draw`. An owner is the actor's arena offset, so ids hold from run to run; an actor kept in one of the game's static tables, the NPCs' and the structures', outside main memory, is keyed by its table and slot instead (step 9b). Within it, instances count in recording order; transforms count by the order their joints' keys (the matrix address, the joint's matrices and the camera) first appear, with the lights' transforms in the same count; frame meshes, for draws emu64 works out on the CPU and for rectangles, count in recording order; texture matrices take ids in their owner's count too, past its joints and lights, by their instance's sections or their frame mesh, so an owner's forgets and snaps cover them. What one actor draws many of, such as the weather's particles, the effects, the field's blocks, the bg items and the logo's layers, takes parts: a part marker opens a part of the innermost owner or part, as the owner `sl_emu64_part(owner, part)`, with counts of its own, keyed by the game's own slot for it, so each keeps its ids whatever the others draw ([rendering.md](rendering.md), emu64). Draws outside every marker have no identity.
3. **Heuristic matching**, off by default. Draws without identity are matched by material, mesh and nearby position. Automatic matching produces artifacts (RT64's documentation calls its version experimental), so it is a last resort, shown in the overlay.

A draw with no identity is drawn at its current-tick state, without blending.

### Snapping

| Cause | Rule |
|---|---|
| No match in the previous frame | Show the current state |
| A tagged object that places a draw in a perspective view jumps further than `snap_distance` (relative to its scale), or any tagged object rotates more than 90° in one tick | Snap that object. An orthographic view's units are its own, so the distance does not apply there. |
| `sl_xform_snap(frame, id)` | Snap an object. Ports call it on teleports, respawns and warps. |
| `sl_owner_snap(frame, owner)` | Snap everything of an owner: an object that jumped, its joints, frame meshes and instances. |
| `sl_camera_cut(frame, view)`, or detection when most of a view's transforms snap at once | Snap the whole view |
| Scene load (`sl_frame_snap_all`), or a history gap longer than 250 ms of simulation time | Snap everything, cameras included |

A snap is explained when something the game did gives it:

- a mark: `SL_SNAP_EXPLICIT` (`SL_XF_SNAP`, `sl_xform_snap` or `sl_owner_snap`), `SL_SNAP_FORGET`, `SL_SNAP_CUT` or `SL_SNAP_ALL`;
- nothing to blend from: `SL_SNAP_UNMATCHED`, a new object or one without an id;
- a history gap: `SL_SNAP_GAP`.

It is unexplained when only the library's checks found it: `SL_SNAP_ROTATION`, `SL_SNAP_DISTANCE`, `SL_SNAP_DUPLICATE` or `SL_SNAP_AUTO_CUT`. Each says a mark is missing or that identity paired two objects. A port marks a real turn past 90° in one tick with `SL_XF_SNAP`. With the `render` module's log at debug, the presenter logs each unexplained snap when it matches the pair: the frame's serial and simulation time, the cause, the transform, its id and the id's owner part (its bits above the ordinal, `id >> 24`), and the view of its first draw. A port that logs its owners' keys at the same level, as `SL_ID(owner, 0) >> 24`, finds the owner by a search of the log (M6 step 17g). Off, the log costs a level check in a pair that has an unexplained snap.

**Motion vectors.** A present also hands back what the last present showed for each transform and view, and whether that is the same object's history. A snap's first present has none, so temporal effects treat it as new content rather than smearing it ([rendering.md](rendering.md), Motion vectors).

**Identity reuse.** Kits call `sl_xform_forget(owner)` when an object is destroyed, so a new object at a reused address is not blended with the old one: none of the owner's transforms, frame meshes or instances matches the frame before. Forgetting an owner does not forget its parts, which are owners of their own: a port forgets a part by `sl_emu64_part(owner, part)` when the game reuses its slot. Keys also carry a generation number when the kit has one.

### Hierarchies

For skinned or jointed models, blending final world matrices can bend limbs during fast whole-body rotation. Ship of Harkinian solves this by blending in actor space, with the actor's own rotation and translation factored out. A kit that knows hierarchy can tag joints as model-relative to their root. The renderer then blends root and joints separately and composes the results.

`sl_xform_set_joint(frame, id, world, root, flags)` tags a joint. The kit still gives world matrices; submission derives each joint's transform relative to its root.

- **Composing.** The presented joint is the presented root times the joint's blended relative transform. A joint therefore lands where the root is shown, even when the root snapped.
- **Snapping.** Turns and jumps are judged relative to the root. A limb on a body spinning past 90° in a tick keeps blending, and a teleport snaps the root without breaking the pose.
- **Fallback.** Relative blending needs the root in both frames under the same id. Without that, the joint blends in world space. It also blends in world space with `SL_XF_LERP`, or when the root's matrix cannot be inverted.
- **Nesting.** Joints of joints are relative to the topmost root, so a hierarchy is flattened to one level.

### State-sampling presentation

Some programs build each presented frame from interpolated game state: a full rewrite, or a port whose renderer is its own code. For them the runtime calls `present(alpha)`, and the program records a frame directly from its previous and current state. pso-rewritten uses this model. Recorded-frame interpolation and state sampling can be mixed: a port can present its main scene by state sampling and its middleware-drawn effects by recorded frames.

### Any rate, for any game

pso-rewritten presents at 300 Hz and above while its simulation keeps the original's 30 Hz ticks, and every game system behaves as on the console because nothing in the simulation sees the display rate. sonarlib makes that generic. It interpolates the recorded frame, not game state, so a port needs no presenter of its own.

| Part | Supplied by | Work per game |
|---|---|---|
| Identity for middleware-drawn objects | The kit | None. Shared by every game on that middleware. |
| Hierarchy tags | The kit | None |
| Owner hook at the game's draw dispatcher | The port | One edit |
| Snap calls at camera cuts, teleports, respawns and warps | The port, or the kit where the middleware owns the camera | Edits at the game's cut and warp sites. Automatic detection covers some, not all: Dusklight flags 40 sites in Twilight Princess by hand. The overlay reports every unexplained snap; until it does, a port's measured runs count them ([validation.md](validation.md), Measured runs). |
| Blending, snapping rules, motion vectors, pacing | sonarlib | None |

Animal Crossing's port shows it: its measured runs, at no rate, 144 Hz and 360 Hz, have zero unexplained snaps since M6 step 9b ([steps/m6-9b.md](steps/m6-9b.md)).

Presentation cost is per presented frame: blend transforms on the GPU, encode, submit. From M6 step 16e, on a device that takes SPIR-V, a pair's records and blend inputs are written once, at its first present, and each present blends its transforms and draws' matrices by one compute dispatch at its alpha, in place in the records the draws read, its cameras and blended draws' fragment blocks on the CPU and pushed as uniforms ([steps/m6-16e.md](steps/m6-16e.md)). From step 16j a pair's cameras are decomposed once, at its first present between 0 and 1, and without motion vectors a pair's first present at alpha 1, as every present with interpolation off is, takes the CPU's path, which at 1 copies the current transforms, with no dispatch ([steps/m6-16j.md](steps/m6-16j.md)). The null sink, Metal and a device that takes only DXIL blend on the CPU (`src/core/render/resolve.cpp`), as does `sl_render_present` when asked for its result. Its budget is 1.5 ms of CPU for 5,000 draws ([validation.md](validation.md)), which leaves room for 360 Hz and above. The frame-rate sweep runs every port at rates from 30 to 360 Hz and uncapped.

## What stays at tick rate

These change only on ticks:

- discrete game outputs: text, flipbook texture frames, animation keyframe and level-of-detail choices made by game code;
- audio.

Frame drops that happened on real hardware under heavy load are not reproduced. Simulation always runs at the nominal rate.

## API sketch

Illustrative. The names settle with the code.

```c
sl_clock_set_rate(rt, (sl_rate){ 30000, 1001 });

/* game thread, game-thread mode */
for (;;) {
    game_tick();                 /* reads input via the kits, simulates, records the frame */
    sl_tick_wait(rt);            /* submit, wait for the next tick, partition input */
}

/* a retrace loop that is not the frame loop, such as a pad manager */
sl_retrace_wait(rt);

/* inside kits or seam files */
sl_xform x = sl_xform_set(f, SL_ID(jobj, 0), &mtx, 0);  /* decomposed; SL_XF_LERP for element lerp */
sl_xform j = sl_xform_set_joint(f, SL_ID(model, joint), &joint_mtx, x, 0);  /* blended relative to x */
sl_owner_begin(f, actor);  /* ... draws ... */  sl_owner_end(f);
sl_xform_snap(f, SL_ID(player, 0));
sl_camera_cut(f, view);
```
