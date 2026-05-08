/*
 * Copyright (c) 2026-Present, Davide Usberti <usbertibox@gmail.com>
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice, this
 * list of conditions and the following disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright notice,
 * this list of conditions and the following disclaimer in the documentation
 * and/or other materials provided with the distribution.
 *
 * 3. Neither the name of the copyright holder nor the names of its
 * contributors may be used to endorse or promote products derived from
 * this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
 * CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
 * OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 199309L
#endif

#include "noctui.h"
#include "xmalloc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Return the current monotonic time in seconds. */
static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

/* Benchmark: fill screen with horizontal lines. */
static int bench_fill(noctuiCtx *ctx) {
    int w = noctui_width(ctx);
    int h = noctui_height(ctx);
    int frames = 200;
    double t0 = now_sec();

    for (int f = 0; f < frames; f++) {
        noctui_clear(ctx);
        for (int y = 0; y < h; y++)
            noctui_draw_hline(ctx, 0, y, w, NOCTUI_LINE_SINGLE,
                              noctui_attr_default(0));
        noctui_present(ctx);
    }

    double t1 = now_sec();
    double fps = frames / (t1 - t0);
    printf("  fill+hline:  %4d frames in %5.2f s = %6.1f FPS\n",
           frames, t1 - t0, fps);
    return 0;
}

/* Benchmark: draw box and centred text. */
static int bench_box(noctuiCtx *ctx) {
    int w = noctui_width(ctx);
    int h = noctui_height(ctx);
    int frames = 200;
    double t0 = now_sec();

    for (int f = 0; f < frames; f++) {
        noctui_clear(ctx);
        noctui_draw_box(ctx, 0, 0, w, h, NOCTUI_BOX_DOUBLE,
                        noctui_attr_default(0));
        noctui_put_str(ctx, 2, 2, "Benchmark running...",
                       noctui_attr_default(NOCTUI_ATTR_BOLD));
        noctui_present(ctx);
    }

    double t1 = now_sec();
    double fps = frames / (t1 - t0);
    printf("  box+str:     %4d frames in %5.2f s = %6.1f FPS\n",
           frames, t1 - t0, fps);
    return 0;
}

int main(void) {
    printf("NocTUI Benchmark\n");
    printf("================\n\n");

    noctuiCtx *ctx = noctui_init();
    if (!ctx) {
        printf("  (not a terminal - CPU path only)\n");
        printf("  Run inside a terminal for full\n");
        printf("  pipeline measurements.\n");
        return 1;
    }

    noctui_set_fps_limit(ctx, 0);

    bench_fill(ctx);
    bench_box(ctx);

    noctui_destroy(ctx);
    return 0;
}
