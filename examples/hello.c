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
#include <string.h>

int main(void)
{
    noctuiCtx *ctx = noctui_init();
    if (!ctx) {
        perror("noctui_init");
        return 1;
    }

    noctui_set_fps_limit(ctx, 30);

    int running = 1;
    NoctuiEvent ev;

    while (running) {
        while (noctui_poll_event(ctx, &ev)) {
            if (ev.type == NOCTUI_EV_KEY) {
                if (ev.data.key.key == NOCTUI_KEY_ESCAPE
                    || ev.data.key.key == NOCTUI_KEY_BACKSPACE
                    || ev.data.key.codepoint == 'q')
                    running = 0;
            }
        }

        int w = noctui_width(ctx);
        int h = noctui_height(ctx);

        noctui_clear(ctx);

        noctui_draw_box(ctx, 0, 0, w, h, NOCTUI_BOX_DOUBLE,
                        noctui_attr_default(NOCTUI_ATTR_BOLD));

        const char *msg = "Hello, NocTUI!";
        int cx = (w - (int)strlen(msg)) / 2;
        int cy = h / 2;

        NoctuiAttr green = noctui_attr_default(NOCTUI_ATTR_BOLD);
        green |= NOCTUI_CM_256_FG;
        green |= (NoctuiAttr)NOCTUI_GREEN << 40;

        noctui_put_str(ctx, cx, cy, msg, green);

        noctui_present(ctx);
    }

    noctui_destroy(ctx);
    return 0;
}
