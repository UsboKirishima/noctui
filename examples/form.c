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

static char      name_buf[64];
static size_t    name_len;
static char      email_buf[64];
static size_t    email_len;
static int       active_field;

/* Draw the form UI into the back buffer. */
static void draw_form(noctuiCtx *ctx) {
    int w = noctui_width(ctx);
    int h = noctui_height(ctx);

    noctui_clear(ctx);

    noctui_draw_box(ctx, 4, 2, w - 8, h - 4, NOCTUI_BOX_ROUNDED,
                    noctui_attr_default(0));

    NoctuiAttr label  = noctui_attr_default(NOCTUI_ATTR_BOLD);
    NoctuiAttr field  = noctui_attr_default(0);
    NoctuiAttr active = noctui_attr_256(
        NOCTUI_WHITE, NOCTUI_BLUE, 0);

    noctui_put_str(ctx, 6, 4, "Name:", label);
    NoctuiAttr na = active_field == 0 ? active : field;
    noctui_fill_rect(ctx, 14, 4, 40, 1, ' ', na);
    noctui_put_str_n(ctx, 14, 4, name_buf, name_len,
                     active_field ? active : label);

    noctui_put_str(ctx, 6, 6, "Email:", label);
    NoctuiAttr ea = active_field == 1 ? active : field;
    noctui_fill_rect(ctx, 14, 6, 40, 1, ' ', ea);
    noctui_put_str_n(ctx, 14, 6, email_buf, email_len,
                     active_field ? active : label);

    const char *hint = "Tab: switch field  |  Esc: quit";
    int hx = (w - (int)strlen(hint)) / 2;
    noctui_put_str(ctx, hx, h - 3, hint,
                   noctui_attr_default(NOCTUI_ATTR_DIM));
}

int main(void) {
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
                if (ev.data.key.key == NOCTUI_KEY_ESCAPE) {
                    running = 0;
                } else if (ev.data.key.key == NOCTUI_KEY_TAB) {
                    active_field = (active_field + 1) % 2;
                } else if (ev.data.key.key == NOCTUI_KEY_ENTER) {
                    running = 0;
                } else if (ev.data.key.key
                           == NOCTUI_KEY_BACKSPACE) {
                    size_t *len = active_field
                                  ? &email_len : &name_len;
                    if (*len > 0) (*len)--;
                } else if (ev.data.key.codepoint >= 0x20
                           && ev.data.key.codepoint <= 0x7E) {
                    char *buf = active_field
                                ? email_buf : name_buf;
                    size_t *len = active_field
                                  ? &email_len : &name_len;
                    if (*len < 63) {
                        buf[*len] =
                            (char)ev.data.key.codepoint;
                        (*len)++;
                    }
                }
            }
        }

        draw_form(ctx);
        noctui_present(ctx);
    }

    noctui_destroy(ctx);
    return 0;
}
