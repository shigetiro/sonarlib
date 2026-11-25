// SPDX-License-Identifier: GPL-3.0-or-later
/* tick30 [--rate HZ] [--uncapped] [--ticks N] [--deterministic] [--dump DIR --dump-tick N] [--plant N]

   Runs the scene (scene.h) and prints each tick's state hash and the hash of the frame it recorded. Both are the same
   at every --rate, which is what the frame-rate sweep checks; --rate 0 presents once per tick with interpolation off.
   --dump writes a state dump (dump.h) of tick N into DIR, and --plant N changes the state on tick N, so sl-dump-compare
   has a divergence to find. */
#include "scene.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static tick30_result result;

int main(int argc, char** argv) {
    tick30_options options;
    memset(&options, 0, sizeof options);
    options.ticks = 90;
    options.present_rate = (sl_rate){60, 1};
    for (int i = 1; i < argc; ++i) {
        const char* arg = argv[i];
        if (strcmp(arg, "--rate") == 0 && i + 1 < argc) {
            const unsigned long hz = strtoul(argv[++i], NULL, 10);
            options.present_rate = hz ? (sl_rate){(uint32_t)hz, 1} : (sl_rate){0, 0};
        } else if (strcmp(arg, "--ticks") == 0 && i + 1 < argc) {
            options.ticks = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(arg, "--uncapped") == 0) {
            options.uncapped = 1;
        } else if (strcmp(arg, "--deterministic") == 0) {
            options.deterministic = 1;
        } else if (strcmp(arg, "--dump") == 0 && i + 1 < argc) {
            options.dump_dir = argv[++i];
        } else if (strcmp(arg, "--dump-tick") == 0 && i + 1 < argc) {
            options.dump_tick = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(arg, "--plant") == 0 && i + 1 < argc) {
            options.plant_tick = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else {
            fprintf(stderr,
                    "usage: tick30 [--rate HZ] [--uncapped] [--ticks N] [--deterministic] [--dump DIR --dump-tick N] "
                    "[--plant N]\n");
            return 2;
        }
    }
    const sl_result status = tick30_run(&options, &result);
    if (status != SL_OK) {
        fprintf(stderr, "tick30: %s\n", sl_result_string(status));
        return 1;
    }
    for (uint32_t i = 0; i < result.tick_count; ++i)
        printf("tick %4" PRIu32 "  state %016" PRIx64 "  frame %016" PRIx64 "\n", i, result.hashes[i],
               result.frame_hashes[i]);
    printf("%" PRIu32 " images, alpha %.3f to %.3f, %" PRIu32 " A presses, %" PRIu32 " ticks dropped, %" PRIu32
           " render problems\n",
           result.presents, result.alpha_min, result.alpha_max, result.presses, result.dropped, result.render_problems);
    return 0;
}
