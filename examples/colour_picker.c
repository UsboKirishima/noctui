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
#include "../noctui.h"
#include <stdio.h>
#include <stdlib.h>

#define PAD         2
#define SWATCH_W    8
#define SWATCH_H    3
#define GRID_COLS   8

static const uint8_t levels[] = {
    0, 36, 72, 108, 144, 180, 216, 255
};

int main(void)
{
    noctuiCtx *ctx = noctui_init();
    if (!ctx) {
        perror("noctui_init");
        return 1;
    }

    noctui_set_fps_limit(ctx, 30);

    int running = 1;
    int selected = 0;
    NoctuiEvent ev;

    while (running) {
        while (noctui_poll_event(ctx, &ev)) {
            if (ev.type == NOCTUI_EV_KEY) {
                if (ev.data.key.key == NOCTUI_KEY_ESCAPE
                    || ev.data.key.codepoint == 'q') {
                    running = 0;
                } else if (ev.data.key.key
                           == NOCTUI_KEY_RIGHT && selected < 63) {
                    selected++;
                } else if (ev.data.key.key
                           == NOCTUI_KEY_LEFT && selected > 0) {
                    selected--;
                } else if (ev.data.key.key
                           == NOCTUI_KEY_DOWN && selected < 56) {
                    selected += 8;
                } else if (ev.data.key.key
                           == NOCTUI_KEY_UP && selected >= 8) {
                    selected -= 8;
                }
            }
        }

        int w = noctui_width(ctx);
        (void)w;

        noctui_clear(ctx);

        noctui_draw_box(ctx, 0, 0,
                        SWATCH_W * GRID_COLS + PAD * 2 + 2,
                        SWATCH_H * 8 + PAD * 2 + 4,
                        NOCTUI_BOX_SINGLE,
                        noctui_attr_default(NOCTUI_ATTR_BOLD));

        int idx = 0;
        for (int r = 0; r < 8; r++) {
            for (int c = 0; c < GRID_COLS; c++) {
                int sx = PAD + 1 + c * SWATCH_W;
                int sy = PAD + 1 + r * SWATCH_H;

                uint8_t red = levels[r];
                uint8_t green = levels[c % GRID_COLS];
                uint8_t blue = levels[(r + c) % 8];

                NoctuiAttr bg = noctui_attr_rgb(
                    ctx,
                    NOCTUI_WHITE, NOCTUI_WHITE, NOCTUI_WHITE,
                    red, green, blue, 0);

                NoctuiAttr border =
                    (idx == selected)
                    ? noctui_attr_default(NOCTUI_ATTR_REVERSE)
                    : noctui_attr_default(0);

                noctui_fill_rect(ctx, sx, sy,
                                 SWATCH_W - 1, SWATCH_H - 1,
                                 ' ', bg);
                noctui_draw_box(ctx, sx, sy,
                                SWATCH_W, SWATCH_H,
                                NOCTUI_BOX_SINGLE, border);
                idx++;
            }
        }

        int sy = PAD + 1 + SWATCH_H * 8 + 2;
        char info[64];
        snprintf(info, sizeof(info),
                 "Selected: %d  (R=%d G=%d B=%d)",
                 selected,
                 levels[selected / GRID_COLS],
                 levels[selected % GRID_COLS],
                 levels[(selected / GRID_COLS
                         + selected % GRID_COLS) % 8]);
        noctui_put_str(ctx, PAD + 1, sy, info,
                       noctui_attr_default(NOCTUI_ATTR_BOLD));

        noctui_present(ctx);
    }

    noctui_destroy(ctx);
    return 0;
}
