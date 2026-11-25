// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Rendering: resources, frame recording, and the presenter's interpolation between the two latest frames.

   Threads. Two roles share this header. The game thread creates and releases resources and records frames: every
   function from sl_mesh_create to sl_frame_submit. The presenter, on the main thread, calls sl_render_present.
   In callback mode (runtime.h) one thread plays both roles. The two meet only at submission: the presenter keeps
   the two latest submitted frames, and neither thread ever waits for the other's work. sl_render_init and
   sl_render_shutdown are for the main thread while no other render call runs; the queries marked "any thread"
   may run anywhere.

   Frames. sl_frame_begin hands out the frame to record. Views, transforms and draws go into it in any order the
   game likes, and sl_frame_submit hands it to the presenter. Each frame holds at most the counts its descriptor
   sets: recording allocates nothing, and a full frame drops the call and counts an overflow (SL_ERROR_BUSY or a
   zero handle) instead of growing.

   Identity. A transform's 64-bit id matches it with the same transform in the previous frame. The presenter blends
   each matched pair at alpha, decomposed: rotation slerped, scale and translation lerped. A transform without a
   match, or one that snaps, shows the current frame's matrix. At alpha 1 every transform and camera is bit-identical
   to the current frame's.

   Sinks. Frames go to a sink. The null sink (SL_RENDER_SINK_NULL) has no GPU device: it checks each submitted frame's
   handles and structure, logs and counts what is wrong, and can hash each frame. The GPU sink (SL_RENDER_SINK_GPU)
   checks and hashes frames the same way, and draws each presented frame into the main target: an image of a fixed size,
   the virtual display. Every window then shows that image, scaled to fit with black bars. With no window it renders all
   the same, for captures and tests (sl_render_read_pixels).

   Not covered: render targets other than the main one and the 2D layer, and queries. */
#ifndef SONAR_RENDER_H
#define SONAR_RENDER_H

#include <sonar/render/device.h>
#include <sonar/render/combiner.h>
#include <sonar/render/resources.h>
#include <sonar/render/frame.h>
#include <sonar/render/present.h>

#endif
