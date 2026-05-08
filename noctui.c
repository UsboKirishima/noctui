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
 *
 * ================================= Design Notes ========================================

 * The core data structures are two congruent cell grids (back and front
 * buffers) and a pre-allocated output write buffer.  The application
 * draws into the back buffer each frame; noctui_present() diffs it
 * against the front buffer and emits only the changed cells as ANSI
 * escape sequences, flushed with a single write(2).
 *
 * This avoids flicker, minimises syscall overhead, and keeps the main
 * render loop malloc-free (the only reallocation happens on SIGWINCH).
 *
 * Input arrives on a dedicated pthread that reads raw bytes from stdin,
 * runs them through an escape-sequence state machine, and pushes
 * NoctuiEvent structs into a lock-free ring buffer.  The application
 * dequeues events from the render thread without blocking the input
 * thread. 
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 199309L
#endif

#include "noctui.h"
#include "xmalloc.h"
#include "platform.h"

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#pragma GCC poison gets sprintf strcpy strcat

/* ── Compile-time constants ───────────────────────────────── */

#define NOCTUI_MAX_COLS             512
#define NOCTUI_MAX_ROWS             256
#define MAX_ESCAPE_BYTES_PER_CELL   64
#define NOCTUI_ESC_BUF_MAX          64
#define NOCTUI_ESC_TIMEOUT_MS       50
#define NOCTUI_DEFAULT_FPS          60
#define NOCTUI_EV_RING_CAP          256

/* ── NoctuiCell — internal cell layout ────────────────────── */

/* A single character cell in the terminal grid.
 *
 * Fields are ordered so that the 64-bit attr field comes first,
 * guaranteeing the struct fits in 16 bytes without padding waste:
 *   8 (attr) + 4 (cp) + 1 (width) + 3 (_pad) = 16.
 *
 * attr:  Packed attribute and colour-mode bitmask.  Layout:
 *          bits  0- 7  Text style flags (NOCTUI_ATTR_*)
 *          bits  8-15  Colour-mode flags (NOCTUI_CM_*)
 *          bits 16-39  Background colour (RGB or palette index)
 *          bits 40-63  Foreground colour (RGB or palette index)
 * cp:    Unicode codepoint (U+0000..U+10FFFF).  0 means "empty"
 *        (used for the trailing half of wide characters).
 * width: Display width in columns (1 for normal, 2 for wide CJK,
 *        0 for the right-hand half of a wide character).
 */
typedef struct {
    uint64_t    attr;
    uint32_t    cp;
    uint8_t     width;
    uint8_t     _pad[3];
} NoctuiCell;

/* ── Context struct ───────────────────────────────────────── */

struct noctuiCtx {
    _Atomic int           cols;       /* Terminal width in cells */
    _Atomic int           rows;       /* Terminal height in cells */

    NoctuiCell           *back;       /* Back buffer (application writes here) */
    NoctuiCell           *front;      /* Front buffer (last frame sent to terminal) */
    size_t                buf_len;    /* Total cells = cols * rows */

    char                 *out_buf;    /* Pre-allocated escape-sequence write buffer */
    size_t                out_cap;    /* Capacity of out_buf in bytes */
    size_t                out_len;    /* Current write position in out_buf */

    struct termios        saved_termios;  /* Terminal state before raw mode */

    uint32_t              caps;       /* Cached colour capabilities */
    uint32_t              flags;      /* Runtime flags (NOCTUI_FLAG_*) */

    volatile sig_atomic_t resize_pending;  /* Non-zero if SIGWINCH was received */

    NoctuiEvent          *ev_ring;    /* Lock-free event ring buffer */
    size_t                ev_cap;     /* Capacity of ev_ring */
    _Atomic size_t        ev_head;    /* Producer index (input thread writes here) */
    _Atomic size_t        ev_tail;    /* Consumer index (main thread reads here) */
    pthread_t             input_tid;  /* Input thread handle */
    _Atomic int           input_running;  /* Non-zero while input thread is active */

    NoctuiResizeFn        resize_cb;      /* User resize callback */
    void                 *resize_cb_user; /* User data for resize callback */

    FILE                 *log_fp;     /* Optional log file pointer */

    unsigned int          fps_limit;        /* Target FPS (0 = unlimited) */
    struct timespec       last_frame_time;  /* Timestamp of the last present */
};

/* ── Signal state ─────────────────────────────────────────── */

/* Global signal-handler state, shared by all signal handlers and
 * the atexit/cleanup path.  Initialised by noctui_init(). */
static struct {
    noctuiCtx            *ctx;            /* Active context (or NULL) */
    struct sigaction      old_sigint;     /* Previous SIGINT handler */
    struct sigaction      old_sigterm;    /* Previous SIGTERM handler */
    struct sigaction      old_sigsegv;    /* Previous SIGSEGV handler */
    struct sigaction      old_sigwinch;   /* Previous SIGWINCH handler */
} sig_state;

/* ── Input parser types ───────────────────────────────────── */

/* Parser states for the escape-sequence state machine. */
#define PARSER_STATE_IDLE       0  /* No escape in progress */
#define PARSER_STATE_ESC        1  /* Received ESC (0x1B) */
#define PARSER_STATE_CSI        2  /* Inside CSI sequence (ESC [ ...) */
#define PARSER_STATE_SS3        3  /* Inside SS3 sequence (ESC O ...) */
#define PARSER_STATE_OSC        4  /* Inside OSC sequence (ESC ] ...) */
#define PARSER_STATE_UTF8       5  /* Inside multi-byte UTF-8 sequence */

/* State machine for parsing terminal escape sequences and UTF-8
 * byte sequences into NoctuiEvent structs. */
typedef struct {
    int      state;                     /* Current parser state */
    char     buf[NOCTUI_ESC_BUF_MAX];   /* Raw escape-sequence buffer */
    size_t   pos;                       /* Current write position in buf */
    int      csi_params[16];            /* Numeric parameters for CSI */
    int      csi_nparams;               /* Number of valid CSI parameters */
    uint32_t utf8_cp;                   /* Partially-received codepoint */
    int      utf8_remain;               /* Remaining continuation bytes */
} InputParser;

/* ── UTF-8 helpers ────────────────────────────────────────── */

/* Encode a Unicode codepoint into a 1-4 byte UTF-8 sequence.
 *
 * Parameters:
 *   cp: Unicode codepoint (U+0000..U+10FFFF).
 *   buf: Output buffer; must have room for at least 4 bytes.
 * Returns: Number of bytes written (1-4).  For invalid codepoints
 *   (> U+10FFFF) emits U+FFFD (3 bytes) and returns 3.
 * Thread Safety: Fully reentrant; no shared state.
 * Example:
 *   char enc[4];
 *   int n = utf8Encode(0x00E9, enc);  // n=2, enc="\xC3\xA9"
 */
static int utf8Encode(uint32_t cp, char buf[4])
{
    if (cp <= 0x7F) {
        buf[0] = (char)cp;
        return 1;
    }
    if (cp <= 0x7FF) {
        buf[0] = (char)(0xC0 | (cp >> 6));
        buf[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp <= 0xFFFF) {
        buf[0] = (char)(0xE0 | (cp >> 12));
        buf[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        buf[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    if (cp <= 0x10FFFF) {
        buf[0] = (char)(0xF0 | (cp >> 18));
        buf[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        buf[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        buf[3] = (char)(0x80 | (cp & 0x3F));
        return 4;
    }
    /* Substitute U+FFFD for out-of-range codepoints */
    buf[0] = (char)0xEF;
    buf[1] = (char)0xBF;
    buf[2] = (char)0xBD;
    return 3;
}

/* Decoder state for incremental UTF-8 decoding (byte-at-a-time). */
typedef struct {
    int state;          /* Internal decoder state (number of continuation bytes remaining) */
    uint32_t cp;        /* Partially-received codepoint */
} Utf8Decoder;

/* Initialise a UTF-8 decoder state to the beginning of a sequence.
 *
 * Parameters:
 *   d: Decoder to initialise (must not be NULL).
 * Thread Safety: Fully reentrant.
 * Example:
 *   Utf8Decoder d;
 *   utf8DecoderInit(&d);
 */
static void utf8DecoderInit(Utf8Decoder *d)
{
    d->state = 0;
    d->cp = 0;
}

/* Feed one byte into the UTF-8 decoder.
 *
 * Parameters:
 *   d: Decoder state (updated in place).
 *   byte: Next byte of input.
 * Returns: 1 when a complete codepoint has been assembled (in d->cp),
 *          0 if more bytes are needed or the byte was invalid.
 * Thread Safety: Fully reentrant.
 * Example:
 *   Utf8Decoder d;
 *   utf8DecoderInit(&d);
 *   unsigned char data[] = {0xC3, 0xA9};
 *   if (utf8DecoderFeed(&d, data[0])) ...  // returns 0
 *   if (utf8DecoderFeed(&d, data[1])) ...  // returns 1, d.cp = 0x00E9
 */
static int utf8DecoderFeed(Utf8Decoder *d, unsigned char byte)
{
    if (d->state == 0) {
        if (byte < 0x80) {
            d->cp = byte;
            return 1;
        }
        if (byte < 0xC0) return 0;
        if (byte < 0xE0) {
            d->state = 1; d->cp = byte & 0x1F; return 0;
        }
        if (byte < 0xF0) {
            d->state = 2; d->cp = byte & 0x0F; return 0;
        }
        if (byte < 0xF8) {
            d->state = 3; d->cp = byte & 0x07; return 0;
        }
        return 0;
    }
    if ((byte & 0xC0) != 0x80) {
        d->state = 0;
        return 0;
    }
    d->cp = (d->cp << 6) | (byte & 0x3F);
    d->state--;
    if (d->state == 0) return 1;
    return 0;
}

/* ── Wide character detection (best-effort) ───────────────── */

/* Return 1 if the codepoint is East Asian Wide (occupies two
 * terminal columns).  Based on the Unicode East Asian Width
 * property.  Best-effort; not every range is covered.
 *
 * Parameters:
 *   cp: Unicode codepoint.
 * Returns: 1 if the character is wide, 0 otherwise.
 * Thread Safety: Fully reentrant.
 * Example:
 *   if (isWideCp(0x4E00)) { ... }  // CJK ideograph → wide
 */
static int isWideCp(uint32_t cp)
{
    if (cp >= 0x1100 &&
        (cp <= 0x115F || cp == 0x2329 || cp == 0x232A ||
         (cp >= 0x2E80 && cp <= 0x2EFF) ||
         (cp >= 0x2F00 && cp <= 0x2FDF) ||
         (cp >= 0x2FF0 && cp <= 0x2FFF) ||
         (cp >= 0x3000 && cp <= 0x303E) ||
         (cp >= 0x3040 && cp <= 0x309F) ||
         (cp >= 0x30A0 && cp <= 0x30FF) ||
         (cp >= 0x3100 && cp <= 0x312F) ||
         (cp >= 0x3130 && cp <= 0x318F) ||
         (cp >= 0x3190 && cp <= 0x31FF) ||
         (cp >= 0x3200 && cp <= 0x33FF) ||
         (cp >= 0x3400 && cp <= 0x4DBF) ||
         (cp >= 0x4E00 && cp <= 0x9FFF) ||
         (cp >= 0xA000 && cp <= 0xA4CF) ||
         (cp >= 0xAC00 && cp <= 0xD7AF) ||
         (cp >= 0xD800 && cp <= 0xDFFF) ||
         (cp >= 0xF900 && cp <= 0xFAFF) ||
         (cp >= 0xFE10 && cp <= 0xFE1F) ||
         (cp >= 0xFE30 && cp <= 0xFE6F) ||
         (cp >= 0xFF01 && cp <= 0xFF60) ||
         (cp >= 0xFFE0 && cp <= 0xFFE6) ||
         (cp >= 0x1B000 && cp <= 0x1B0FF) ||
         (cp >= 0x1D000 && cp <= 0x1D1FF) ||
         (cp >= 0x20000 && cp <= 0x2A6DF) ||
         (cp >= 0x2A700 && cp <= 0x2B73F) ||
         (cp >= 0x2B740 && cp <= 0x2B81F) ||
         (cp >= 0x2F800 && cp <= 0x2FA1F)))
        return 1;
    return 0;
}

/* ── ANSI-256 colour quantizer ────────────────────────────── */

/* Convert a 24-bit RGB colour to the nearest colour in the ANSI
 * 256-colour palette (the "xterm-256" palette).
 *
 * The palette has:
 *   - 16 system colours (indices 0-15)
 *   - 216 colour-cube colours (indices 16-231): 6×6×6
 *   - 24 grey ramp colours (indices 232-255)
 *
 * Parameters:
 *   r: Red component (0-255).
 *   g: Green component (0-255).
 *   b: Blue component (0-255).
 * Returns: ANSI-256 palette index (0-255).
 * Thread Safety: Fully reentrant.
 * Example:
 *   int idx = rgbToAnsi256(255, 0, 0);  // ≈ 196 (bright red)
 */
static int rgbToAnsi256(uint8_t r, uint8_t g, uint8_t b)
{
    if (r == g && g == b) {
        if (r < 8) return 16;
        if (r > 248) return 231;
        return 232 + (int)((r - 8) / 10);
    }
    int ri = (int)(r * 5 / 255);
    int gi = (int)(g * 5 / 255);
    int bi = (int)(b * 5 / 255);
    return 16 + (36 * ri) + (6 * gi) + bi;
}

/* ── Output buffer helpers ────────────────────────────────── */

/* Append raw bytes to the output buffer at the current write
 * position.  Advances ctx->out_len.
 *
 * Parameters:
 *   ctx:  Context (must not be NULL).
 *   data: Pointer to bytes to append.
 *   len:  Number of bytes to append.
 * Returns: NOCTUI_OK on success, NOCTUI_ERR_OVERFLOW if the
 *   buffer capacity would be exceeded.
 * Thread Safety: Only safe to call from the render thread.
 */
static int outAppend(noctuiCtx *ctx, const char *data, size_t len)
{
    if (ctx->out_len + len > ctx->out_cap)
        return NOCTUI_ERR_OVERFLOW;
    memcpy(ctx->out_buf + ctx->out_len, data, len);
    ctx->out_len += len;
    return NOCTUI_OK;
}

/* Format a string and append it to the output buffer
 * (printf-style convenience wrapper).
 *
 * Parameters:
 *   ctx: Context (must not be NULL).
 *   fmt: printf format string.
 *   ...: Format arguments.
 * Returns: NOCTUI_OK on success,
 *          NOCTUI_ERR_OVERFLOW if buffer would be exceeded,
 *          NOCTUI_ERR_IO if vsnprintf fails.
 * Thread Safety: Only safe to call from the render thread.
 */
static int outPrintf(noctuiCtx *ctx, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    size_t avail = ctx->out_cap - ctx->out_len;
    int n = vsnprintf(ctx->out_buf + ctx->out_len, avail, fmt, ap);
    va_end(ap);
    if (n < 0) return NOCTUI_ERR_IO;
    if ((size_t)n >= avail) return NOCTUI_ERR_OVERFLOW;
    ctx->out_len += (size_t)n;
    return NOCTUI_OK;
}

/* Append a CUP (Cursor Position) escape sequence to move the
 * cursor to (col, row).  Coordinates are 0-based; the escape
 * uses 1-based values as required by the VT500 spec.
 *
 * The escape emitted is: ESC [ row+1 ; col+1 H
 *
 * Parameters:
 *   ctx: Context (must not be NULL).
 *   col: Column (0-based).
 *   row: Row (0-based).
 * Returns: NOCTUI_OK or NOCTUI_ERR_OVERFLOW.
 * Thread Safety: Only safe to call from the render thread.
 */
static int outMoveCursor(noctuiCtx *ctx, int col, int row)
{
    return outPrintf(ctx, "\033[%d;%dH", row + 1, col + 1);
}

/* UTF-8 encode a codepoint and append the bytes to the output
 * buffer.
 *
 * Parameters:
 *   ctx: Context (must not be NULL).
 *   cp:  Unicode codepoint to encode and append.
 * Returns: NOCTUI_OK or NOCTUI_ERR_OVERFLOW.
 * Thread Safety: Only safe to call from the render thread.
 */
static int outWriteCodepoint(noctuiCtx *ctx, uint32_t cp)
{
    char enc[4];
    int n = utf8Encode(cp, enc);
    return outAppend(ctx, enc, (size_t)n);
}

/* Emit SGR (Select Graphic Rendition) escape sequences for the
 * given attribute value.  Always resets first with "\033[0m",
 * then builds up the requested styles and colours.
 *
 * Supports text attributes (bold, dim, italic, underline, blink,
 * reverse, strike) and foreground/background colours in three
 * modes: 8-colour, 256-colour palette, and 24-bit true colour.
 *
 * Parameters:
 *   ctx:  Context (must not be NULL).
 *   attr: Packed attribute value (see NoctuiAttr layout).
 * Returns: NOCTUI_OK or NOCTUI_ERR_OVERFLOW.
 * Thread Safety: Only safe to call from the render thread.
 */
static int outSetAttr(noctuiCtx *ctx, NoctuiAttr attr)
{
    uint8_t t = (uint8_t)(attr & 0xFF);
    uint16_t cm = (uint16_t)((attr >> 8) & 0xFF);

    if (!t && !cm)
        return outAppend(ctx, "\033[0m", 4);

    int ret = outAppend(ctx, "\033[0m", 4);
    if (ret < 0) return ret;

    if (t & NOCTUI_ATTR_BOLD) {
        ret = outAppend(ctx, "\033[1m", 4); if (ret < 0) return ret;
    }
    if (t & NOCTUI_ATTR_DIM) {
        ret = outAppend(ctx, "\033[2m", 4); if (ret < 0) return ret;
    }
    if (t & NOCTUI_ATTR_ITALIC) {
        ret = outAppend(ctx, "\033[3m", 4); if (ret < 0) return ret;
    }
    if (t & NOCTUI_ATTR_UNDERLINE) {
        ret = outAppend(ctx, "\033[4m", 4); if (ret < 0) return ret;
    }
    if (t & NOCTUI_ATTR_BLINK) {
        ret = outAppend(ctx, "\033[5m", 4); if (ret < 0) return ret;
    }
    if (t & NOCTUI_ATTR_REVERSE) {
        ret = outAppend(ctx, "\033[7m", 4); if (ret < 0) return ret;
    }
    if (t & NOCTUI_ATTR_STRIKE) {
        ret = outAppend(ctx, "\033[9m", 4); if (ret < 0) return ret;
    }

    uint32_t fg = (uint32_t)((attr >> 40) & 0xFFFFFF);
    uint32_t bg = (uint32_t)((attr >> 16) & 0xFFFFFF);

    if (cm & NOCTUI_CM_RGB_FG) {
        uint8_t r = (uint8_t)(fg >> 16);
        uint8_t g = (uint8_t)(fg >> 8);
        uint8_t b = (uint8_t)(fg);
        ret = outPrintf(ctx, "\033[38;2;%d;%d;%dm", r, g, b);
        if (ret < 0) return ret;
    } else if (cm & NOCTUI_CM_256_FG) {
        ret = outPrintf(ctx, "\033[38;5;%dm", (int)(fg & 0xFF));
        if (ret < 0) return ret;
    } else if (!(cm & NOCTUI_CM_DEFAULT_FG)) {
        ret = outPrintf(ctx, "\033[%dm", 30 + (int)(fg & 0xFF));
        if (ret < 0) return ret;
    }

    if (cm & NOCTUI_CM_RGB_BG) {
        uint8_t r = (uint8_t)(bg >> 16);
        uint8_t g = (uint8_t)(bg >> 8);
        uint8_t b = (uint8_t)(bg);
        ret = outPrintf(ctx, "\033[48;2;%d;%d;%dm", r, g, b);
        if (ret < 0) return ret;
    } else if (cm & NOCTUI_CM_256_BG) {
        ret = outPrintf(ctx, "\033[48;5;%dm", (int)(bg & 0xFF));
        if (ret < 0) return ret;
    } else if (!(cm & NOCTUI_CM_DEFAULT_BG)) {
        ret = outPrintf(ctx, "\033[%dm", 40 + (int)(bg & 0xFF));
        if (ret < 0) return ret;
    }

    return NOCTUI_OK;
}

/* ── Input parse helpers (forward declarations) ──────────── */

static int parseCsi(InputParser *p, unsigned char final,
                    NoctuiEvent *ev);
static int parseSs3(InputParser *p, unsigned char final,
                    NoctuiEvent *ev);
static int parseSgrMouse(int cb, int cx, int cy, NoctuiEvent *ev);

/* ── Input parser state machine ───────────────────────────── */

/* Initialise an InputParser to the IDLE state.  Must be called
 * before the first call to parserFeed().
 *
 * Parameters:
 *   p: Parser to initialise (must not be NULL).
 * Thread Safety: Fully reentrant.
 * Example:
 *   InputParser p;
 *   parserInit(&p);
 */
static void parserInit(InputParser *p)
{
    memset(p, 0, sizeof(*p));
}

/* Feed one raw byte into the escape-sequence state machine.
 *
 * The state machine handles:
 *   - 7-bit ASCII (single-byte keys)
 *   - UTF-8 multi-byte sequences
 *   - CSI sequences (ESC [ ...)
 *   - SS3 sequences (ESC O ...)
 *   - OSC sequences (ESC ] ...)
 *   - Alt+key (ESC followed by a printable character)
 *
 * Parameters:
 *   p:    Parser state (updated in place).
 *   byte: Next raw byte from the terminal.
 *   ev:   Out-parameter; filled with the parsed event when
 *         the function returns 1.
 * Returns: 1 if a complete NoctuiEvent has been produced in *ev,
 *          0 if more bytes are needed or the input was invalid.
 * Thread Safety: Fully reentrant; no shared state.
 */
static int parserFeed(InputParser *p, unsigned char byte,
                      NoctuiEvent *ev)
{
    memset(ev, 0, sizeof(*ev));

    switch (p->state) {
    case PARSER_STATE_IDLE:
        if (byte == 0x1B) {
            p->state = PARSER_STATE_ESC;
            p->pos = 0;
            return 0;
        }
        if (byte < 0x80) {
            ev->type = NOCTUI_EV_KEY;
            ev->data.key.codepoint = byte;
            ev->data.key.key = NOCTUI_KEY_UNKNOWN;
            if (byte == 0x0A || byte == 0x0D) {
                ev->data.key.key = NOCTUI_KEY_ENTER;
                ev->data.key.codepoint = 0;
            } else if (byte == 0x09) {
                ev->data.key.key = NOCTUI_KEY_TAB;
                ev->data.key.codepoint = 0;
            } else if (byte == 0x7F || byte == 0x08) {
                ev->data.key.key = NOCTUI_KEY_BACKSPACE;
                ev->data.key.codepoint = 0;
            } else if (byte < 0x20) {
                ev->data.key.codepoint = 0;
                ev->data.key.mods = NOCTUI_MOD_CTRL;
            }
            return 1;
        }
        if ((byte & 0xE0) == 0xC0) {
            p->state = PARSER_STATE_UTF8;
            p->utf8_cp = byte & 0x1F;
            p->utf8_remain = 1;
            return 0;
        }
        if ((byte & 0xF0) == 0xE0) {
            p->state = PARSER_STATE_UTF8;
            p->utf8_cp = byte & 0x0F;
            p->utf8_remain = 2;
            return 0;
        }
        if ((byte & 0xF8) == 0xF0) {
            p->state = PARSER_STATE_UTF8;
            p->utf8_cp = byte & 0x07;
            p->utf8_remain = 3;
            return 0;
        }
        return 0;

    case PARSER_STATE_UTF8:
        if ((byte & 0xC0) != 0x80) {
            p->state = PARSER_STATE_IDLE;
            return 0;
        }
        p->utf8_cp = (p->utf8_cp << 6) | (byte & 0x3F);
        p->utf8_remain--;
        if (p->utf8_remain == 0) {
            p->state = PARSER_STATE_IDLE;
            ev->type = NOCTUI_EV_KEY;
            ev->data.key.codepoint = p->utf8_cp;
            return 1;
        }
        return 0;

    case PARSER_STATE_ESC:
        if (p->pos == 0 && byte == '[') {
            p->state = PARSER_STATE_CSI;
            p->pos = 0;
            p->csi_nparams = 0;
            memset(p->csi_params, 0, sizeof(p->csi_params));
            return 0;
        }
        if (p->pos == 0 && byte == 'O') {
            p->state = PARSER_STATE_SS3;
            p->pos = 0;
            return 0;
        }
        if (p->pos == 0 && byte == ']') {
            p->state = PARSER_STATE_OSC;
            p->pos = 0;
            return 0;
        }
        /* Bare ESC + printable character = Alt+key */
        p->state = PARSER_STATE_IDLE;
        ev->type = NOCTUI_EV_KEY;
        ev->data.key.codepoint = byte;
        ev->data.key.mods = NOCTUI_MOD_ALT;
        return 1;

    case PARSER_STATE_CSI:
        if (p->pos < sizeof(p->buf) - 1)
            p->buf[p->pos++] = (char)byte;
        if (byte >= 0x40 && byte <= 0x7E) {
            p->state = PARSER_STATE_IDLE;
            return parseCsi(p, byte, ev);
        }
        if (p->pos >= sizeof(p->buf) - 1) {
            p->state = PARSER_STATE_IDLE;
            return 0;
        }
        if (byte >= '0' && byte <= '9') {
            int idx = p->csi_nparams;
            p->csi_params[idx] =
                p->csi_params[idx] * 10 + (byte - '0');
        } else if (byte == ';') {
            if (p->csi_nparams < 15)
                p->csi_nparams++;
            p->csi_params[p->csi_nparams] = 0;
        }
        return 0;

    case PARSER_STATE_SS3:
        if (p->pos < sizeof(p->buf) - 1)
            p->buf[p->pos++] = (char)byte;
        if (byte >= 0x40 && byte <= 0x7E) {
            p->state = PARSER_STATE_IDLE;
            return parseSs3(p, byte, ev);
        }
        if (p->pos >= sizeof(p->buf) - 1) {
            p->state = PARSER_STATE_IDLE;
            return 0;
        }
        return 0;

    case PARSER_STATE_OSC:
        if (byte == 0x1B || byte == 0x07) {
            p->state = PARSER_STATE_IDLE;
            return 0;
        }
        if (p->pos < sizeof(p->buf) - 1)
            p->buf[p->pos++] = (char)byte;
        else
            p->state = PARSER_STATE_IDLE;
        return 0;
    }
    return 0;
}

/* ── Parse helper implementations ─────────────────────────── */

/* Parse an SGR-encoded mouse event from CSI parameters.
 * SGR mouse encoding is: ESC [ < cb ; cx ; cy M
 *
 * Parameters:
 *   cb: Button + modifier byte.
 *   cx: X coordinate (1-based from terminal).
 *   cy: Y coordinate (1-based from terminal).
 *   ev: Out-parameter; filled with the parsed mouse event.
 * Returns: 1 (always produces a valid event).
 * Thread Safety: Fully reentrant.
 */
static int parseSgrMouse(int cb, int cx, int cy, NoctuiEvent *ev)
{
    ev->type = NOCTUI_EV_MOUSE;
    ev->data.mouse.button = (uint8_t)(cb & 0x03);
    if (cb & 0x20) ev->data.mouse.action = 2;  /* Release */
    else if (cb & 0x40) ev->data.mouse.action = 0;  /* Move */
    else ev->data.mouse.action = 1;                 /* Press */
    ev->data.mouse.x = (int16_t)(cx - 1);
    ev->data.mouse.y = (int16_t)(cy - 1);
    if (cb & 0x04) ev->data.mouse.mods |= NOCTUI_MOD_SHIFT;
    if (cb & 0x08) ev->data.mouse.mods |= NOCTUI_MOD_ALT;
    if (cb & 0x10) ev->data.mouse.mods |= NOCTUI_MOD_CTRL;
    int b = cb & 0x43;
    if (b == 0x40) ev->data.mouse.scroll_delta = -1;
    else if (b == 0x41) ev->data.mouse.scroll_delta = 1;
    return 1;
}

/* Parse a CSI (ESC [ ... final-byte) sequence into a key event.
 *
 * Handles:
 *   - Cursor keys (A/B/C/D)
 *   - Home/End (H/F)
 *   - Insert/Delete/PageUp/PageDown/F5-F12 (tilde codes)
 *   - SGR mouse events
 *   - Modifier prefixes (Shift/Alt/Ctrl combinations)
 *
 * Parameters:
 *   p:     Parser state with accumulated CSI parameters.
 *   final: The final byte of the CSI sequence (0x40-0x7E).
 *   ev:    Out-parameter; filled with the parsed key event.
 * Returns: 1 if a valid key event was produced, 0 otherwise.
 * Thread Safety: Fully reentrant.
 */
static int parseCsi(InputParser *p, unsigned char final,
                    NoctuiEvent *ev)
{
    int nparams = p->csi_nparams + 1;
    int p0 = p->csi_params[0];
    int p1 = p->csi_params[1];

    if (final == 'A') {
        ev->data.key.key = NOCTUI_KEY_UP; goto key_done;
    }
    if (final == 'B') {
        ev->data.key.key = NOCTUI_KEY_DOWN; goto key_done;
    }
    if (final == 'C') {
        ev->data.key.key = NOCTUI_KEY_RIGHT; goto key_done;
    }
    if (final == 'D') {
        ev->data.key.key = NOCTUI_KEY_LEFT; goto key_done;
    }
    if (final == 'H') {
        ev->data.key.key = NOCTUI_KEY_HOME; goto key_done;
    }
    if (final == 'F') {
        ev->data.key.key = NOCTUI_KEY_END; goto key_done;
    }

    if (final == '~') {
        switch (p0) {
        case 2:  ev->data.key.key = NOCTUI_KEY_INSERT;  goto key_done;
        case 3:  ev->data.key.key = NOCTUI_KEY_DELETE;  goto key_done;
        case 5:  ev->data.key.key = NOCTUI_KEY_PAGE_UP; goto key_done;
        case 6:  ev->data.key.key = NOCTUI_KEY_PAGE_DOWN;
                 goto key_done;
        case 15: ev->data.key.key = NOCTUI_KEY_F5;      goto key_done;
        case 17: ev->data.key.key = NOCTUI_KEY_F6;      goto key_done;
        case 18: ev->data.key.key = NOCTUI_KEY_F7;      goto key_done;
        case 19: ev->data.key.key = NOCTUI_KEY_F8;      goto key_done;
        case 20: ev->data.key.key = NOCTUI_KEY_F9;      goto key_done;
        case 21: ev->data.key.key = NOCTUI_KEY_F10;     goto key_done;
        case 23: ev->data.key.key = NOCTUI_KEY_F11;     goto key_done;
        case 24: ev->data.key.key = NOCTUI_KEY_F12;     goto key_done;
        }
    }

    if (final == 'M' && p0 >= 32 && nparams >= 3)
        return parseSgrMouse(p0, p1, p->csi_params[2], ev);

    return 0;

key_done:
    if (nparams >= 2 && p1 > 0) {
        if (p1 == 2) ev->data.key.mods |= NOCTUI_MOD_SHIFT;
        if (p1 == 3) ev->data.key.mods |= NOCTUI_MOD_ALT;
        if (p1 == 4)
            ev->data.key.mods |= NOCTUI_MOD_SHIFT | NOCTUI_MOD_ALT;
        if (p1 == 5) ev->data.key.mods |= NOCTUI_MOD_CTRL;
        if (p1 == 6)
            ev->data.key.mods |= NOCTUI_MOD_SHIFT | NOCTUI_MOD_CTRL;
        if (p1 == 7)
            ev->data.key.mods |= NOCTUI_MOD_ALT | NOCTUI_MOD_CTRL;
        if (p1 == 8)
            ev->data.key.mods |= NOCTUI_MOD_SHIFT
                               | NOCTUI_MOD_ALT
                               | NOCTUI_MOD_CTRL;
    }
    ev->type = NOCTUI_EV_KEY;
    return 1;
}

/* Parse an SS3 (ESC O ...) sequence into a function-key event.
 * SS3 is used by xterm and most emulators for F1-F4.
 *
 * Parameters:
 *   p:     Parser state (unused for SS3).
 *   final: The final byte of the SS3 sequence (P/Q/R/S).
 *   ev:    Out-parameter; filled with the parsed key event.
 * Returns: 1 if a valid key event was produced, 0 otherwise.
 * Thread Safety: Fully reentrant.
 */
static int parseSs3(InputParser *p, unsigned char final,
                    NoctuiEvent *ev)
{
    (void)p;
    switch (final) {
    case 'P': ev->data.key.key = NOCTUI_KEY_F1;  goto ss3_key;
    case 'Q': ev->data.key.key = NOCTUI_KEY_F2;  goto ss3_key;
    case 'R': ev->data.key.key = NOCTUI_KEY_F3;  goto ss3_key;
    case 'S': ev->data.key.key = NOCTUI_KEY_F4;  goto ss3_key;
    }
    return 0;

ss3_key:
    ev->type = NOCTUI_EV_KEY;
    return 1;
}

/* ── Input thread ─────────────────────────────────────────── */

/* Background thread entry point: reads raw bytes from stdin,
 * feeds them to the escape-sequence parser, and pushes completed
 * events into the lock-free ring buffer.
 *
 * The thread polls stdin every 50 ms and exits when
 * ctx->input_running is set to 0.
 *
 * Parameters:
 *   arg: Pointer to the noctuiCtx (passed as void* for pthread).
 * Returns: NULL (always).
 * Thread Safety: Runs on a dedicated thread; reads stdin and
 *   writes to ev_ring (producer side of lock-free queue).
 */
static void *inputThreadFn(void *arg)
{
    noctuiCtx *ctx = (noctuiCtx *)arg;
    InputParser parser;
    parserInit(&parser);

    unsigned char ch;
    NoctuiEvent ev;

    while (atomic_load(&ctx->input_running)) {
        int ret = noctui__poll_stdin(50);
        if (ret < 0) break;
        if (ret == 0) continue;

        ssize_t n = read(STDIN_FILENO, &ch, 1);
        if (n <= 0) continue;

        if (parserFeed(&parser, ch, &ev)) {
            size_t head = atomic_load(&ctx->ev_head);
            size_t tail = atomic_load(&ctx->ev_tail);
            size_t next = (head + 1) % ctx->ev_cap;
            if (next != tail) {
                ctx->ev_ring[head] = ev;
                atomic_store(&ctx->ev_head, next);
            }
        }
    }
    return NULL;
}

/* ── Buffer management ────────────────────────────────────── */

/* Allocate or reallocate both cell buffers and the output escape
 * buffer for the given terminal dimensions.  The front buffer is
 * zeroed so a full redraw occurs on the next present.
 *
 * Previous buffers are freed.  On failure, context may be left in
 * an inconsistent state.
 *
 * Parameters:
 *   ctx:  Context whose buffers will be (re)allocated.
 *   cols: New terminal width in cells.
 *   rows: New terminal height in cells.
 * Returns: NOCTUI_OK on success, NOCTUI_ERR_NOMEM on allocation
 *   failure (xmalloc aborts, so this never actually returns on
 *   failure).
 * Thread Safety: Only safe to call from the render thread.
 */
static int allocateBuffers(noctuiCtx *ctx, int cols, int rows)
{
    size_t n = (size_t)cols * (size_t)rows;
    size_t sz = n * sizeof(NoctuiCell);

    NoctuiCell *new_back = (NoctuiCell *)xmalloc(sz);
    NoctuiCell *new_front = (NoctuiCell *)xmalloc(sz);
    char *new_out = (char *)xmalloc(n * MAX_ESCAPE_BYTES_PER_CELL);

    xfree(ctx->back);
    xfree(ctx->front);
    xfree(ctx->out_buf);

    ctx->back = new_back;
    ctx->front = new_front;
    ctx->out_buf = new_out;
    ctx->buf_len = n;
    ctx->out_cap = n * MAX_ESCAPE_BYTES_PER_CELL;
    ctx->out_len = 0;

    atomic_store(&ctx->cols, cols);
    atomic_store(&ctx->rows, rows);

    memset(ctx->front, 0, sz);

    return NOCTUI_OK;
}

/* Reset a single cell to its default state: space character,
 * no attributes, width = 1.
 *
 * Parameters:
 *   cell: Cell to reset (must not be NULL).
 * Thread Safety: Fully reentrant.
 */
static void setDefaultCell(NoctuiCell *cell)
{
    cell->cp = ' ';
    cell->attr = 0;
    cell->width = 1;
}

/* ── atexit cleanup ───────────────────────────────────────── */

/* Cleanup function registered via atexit() during noctui_init().
 * Stops the input thread, restores the terminal to its original
 * mode, shows the cursor, exits the alternate screen (if active),
 * and frees all heap allocations.
 *
 * Thread Safety: Called during process exit; no concurrent calls.
 */
static void atexitCleanup(void)
{
    noctuiCtx *ctx = sig_state.ctx;
    if (!ctx) return;
    if (atomic_exchange(&ctx->input_running, 0))
        pthread_join(ctx->input_tid, NULL);

    const char *seq;
    if (!(ctx->flags & NOCTUI_FLAG_NO_ALT_SCREEN))
        seq = "\033[?1049l\033[?25h";
    else
        seq = "\033[?25h";
    write(STDOUT_FILENO, seq, strlen(seq));
    noctui__exit_raw_mode(&ctx->saved_termios);

    xfree(ctx->back);
    xfree(ctx->front);
    xfree(ctx->out_buf);
    xfree(ctx->ev_ring);
}

/* ── Signal handlers ──────────────────────────────────────── */

/* Restore the terminal to a usable state by exiting the alternate
 * screen (if active), showing the cursor, and restoring termios.
 * This version calls tcsetattr and is NOT async-signal-safe —
 * it should only be used from SIGINT/SIGTERM handlers where the
 * process is about to exit anyway.
 *
 * Parameters:
 *   ctx: Context whose terminal state to restore.
 * Thread Safety: Not safe; only called from signal handlers.
 */
static void sigRestoreTerm(noctuiCtx *ctx)
{
    const char *seq;
    if (!(ctx->flags & NOCTUI_FLAG_NO_ALT_SCREEN))
        seq = "\033[?1049l\033[?25h";
    else
        seq = "\033[?25h";
    write(STDOUT_FILENO, seq, strlen(seq));
    noctui__exit_raw_mode(&ctx->saved_termios);
}

/* Restore the terminal using only write() calls (no tcsetattr).
 * This IS async-signal-safe and suitable for SIGSEGV handlers
 * where only a subset of POSIX functions may be called.
 *
 * Parameters:
 *   ctx: Context whose terminal to restore.
 * Thread Safety: Not safe; only called from signal handlers.
 */
static void sigRestoreTermAsync(noctuiCtx *ctx)
{
    const char *seq;
    if (!(ctx->flags & NOCTUI_FLAG_NO_ALT_SCREEN))
        seq = "\033[?1049l\033[?25h";
    else
        seq = "\033[?25h";
    write(STDOUT_FILENO, seq, strlen(seq));
}

/* SIGINT handler: restore the terminal, re-raise the signal with
 * the default disposition so the process terminates normally.
 */
static void sigIntHandler(int signo)
{
    (void)signo;
    noctuiCtx *ctx = sig_state.ctx;
    if (ctx) {
        sigRestoreTerm(ctx);
        signal(SIGINT, SIG_DFL);
        raise(SIGINT);
    }
}

/* SIGTERM handler: restore the terminal, re-raise the signal with
 * the default disposition so the process terminates normally.
 */
static void sigTermHandler(int signo)
{
    (void)signo;
    noctuiCtx *ctx = sig_state.ctx;
    if (ctx) {
        sigRestoreTerm(ctx);
        signal(SIGTERM, SIG_DFL);
        raise(SIGTERM);
    }
}

/* SIGSEGV handler: restore the terminal using only async-signal-safe
 * operations, then re-raise with default disposition.  No tcsetattr
 * call (not async-signal-safe).
 */
static void sigSegvHandler(int signo)
{
    (void)signo;
    noctuiCtx *ctx = sig_state.ctx;
    if (ctx)
        sigRestoreTermAsync(ctx);
    signal(SIGSEGV, SIG_DFL);
    raise(SIGSEGV);
}

/* SIGWINCH handler: set the resize_pending flag so the render
 * loop picks up the new terminal size on the next present.
 */
static void sigWinchHandler(int signo)
{
    (void)signo;
    noctuiCtx *ctx = sig_state.ctx;
    if (ctx)
        ctx->resize_pending = 1;
}

/* ── Public API: lifecycle ────────────────────────────────── */

/* Initialise a new NocTUI context.
 *
 * This function:
 *   1. Allocates and zero-initialises the context struct.
 *   2. Probes terminal colour capabilities (environment variables).
 *   3. Queries terminal size (TIOCGWINSZ), clamped to [1..MAX].
 *   4. Allocates cell buffers and the output escape buffer.
 *   5. Switches stdin to raw mode (see noctui__enter_raw_mode).
 *   6. Installs signal handlers for SIGINT, SIGTERM, SIGSEGV,
 *      and SIGWINCH.
 *   7. Registers an atexit() cleanup handler.
 *   8. Switches to the alternate screen (unless
 *      NOCTUI_FLAG_NO_ALT_SCREEN is set later) and hides the
 *      cursor.
 *   9. Records the initial timestamp for FPS limiting.
 *
 * Returns: Pointer to the new context, or NULL on failure.
 * Thread Safety: Not safe to call concurrently.
 * Example:
 *   noctuiCtx *ctx = noctui_init();
 *   if (!ctx) { fprintf(stderr, "init failed\n"); return 1; }
 */
noctuiCtx *noctui_init(void)
{
    noctuiCtx *ctx = (noctuiCtx *)xcalloc(1, sizeof(noctuiCtx));

    ctx->fps_limit = NOCTUI_DEFAULT_FPS;
    ctx->ev_cap = NOCTUI_EV_RING_CAP;
    ctx->ev_ring = (NoctuiEvent *)xcalloc(
        ctx->ev_cap, sizeof(NoctuiEvent));
    clock_gettime(CLOCK_MONOTONIC, &ctx->last_frame_time);

    ctx->caps = (uint32_t)noctui__detect_caps();

    int cols = 80, rows = 24;
    noctui__get_term_size(&cols, &rows);
    if (cols < 1) cols = 80;
    if (rows < 1) rows = 24;
    if (cols > NOCTUI_MAX_COLS) cols = NOCTUI_MAX_COLS;
    if (rows > NOCTUI_MAX_ROWS) rows = NOCTUI_MAX_ROWS;

    if (allocateBuffers(ctx, cols, rows) < 0)
        goto fail;

    if (noctui__enter_raw_mode(&ctx->saved_termios) < 0)
        goto fail;

    sig_state.ctx = ctx;
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));

    sa.sa_handler = sigIntHandler;
    sigaction(SIGINT, &sa, &sig_state.old_sigint);
    sa.sa_handler = sigTermHandler;
    sigaction(SIGTERM, &sa, &sig_state.old_sigterm);
    sa.sa_handler = sigSegvHandler;
    sigaction(SIGSEGV, &sa, &sig_state.old_sigsegv);
    sa.sa_handler = sigWinchHandler;
    sigaction(SIGWINCH, &sa, &sig_state.old_sigwinch);

    atexit(atexitCleanup);

    if (!(ctx->flags & NOCTUI_FLAG_NO_ALT_SCREEN))
        write(STDOUT_FILENO, "\033[?1049h", 8);

    write(STDOUT_FILENO, "\033[?25l", 6);

    return ctx;

fail:
    xfree(ctx->back);
    xfree(ctx->front);
    xfree(ctx->out_buf);
    xfree(ctx->ev_ring);
    xfree(ctx);
    return NULL;
}

/* Destroy a NocTUI context and restore the terminal to its
 * original state.
 *
 * This function:
 *   1. Stops the input thread (waits for it to join).
 *   2. Restores the terminal (exits alt screen, shows cursor).
 *   3. Frees all heap allocations (buffers, event ring, context).
 *
 * Parameters:
 *   ctx: Context to destroy (may be NULL).
 * Thread Safety: Not safe to call concurrently.
 * Example:
 *   noctui_destroy(ctx);
 */
void noctui_destroy(noctuiCtx *ctx)
{
    if (!ctx) return;

    if (atomic_exchange(&ctx->input_running, 0))
        pthread_join(ctx->input_tid, NULL);

    sig_state.ctx = NULL;

    sigRestoreTerm(ctx);

    xfree(ctx->back);
    xfree(ctx->front);
    xfree(ctx->out_buf);
    xfree(ctx->ev_ring);
    xfree(ctx);
}

/* Manually enter raw mode (if the context was created with
 * NOCTUI_FLAG_NO_ALT_SCREEN and raw mode was not entered at
 * init time).  This is rarely needed; init handles it.
 *
 * Parameters:
 *   ctx: Context.
 * Returns: 0 on success, -1 on error.
 * Thread Safety: Not safe to call concurrently.
 */
int noctui_enter_raw_mode(noctuiCtx *ctx)
{
    if (!ctx) return -1;
    return noctui__enter_raw_mode(&ctx->saved_termios);
}

/* Manually exit raw mode, restoring the original terminal
 * attributes saved at init time.
 *
 * Parameters:
 *   ctx: Context (may be NULL).
 * Thread Safety: Not safe to call concurrently.
 */
void noctui_exit_raw_mode(noctuiCtx *ctx)
{
    if (!ctx) return;
    noctui__exit_raw_mode(&ctx->saved_termios);
}

/* ── Public API: terminal queries ─────────────────────────── */

/* Return the current terminal width in character cells.
 *
 * Parameters:
 *   ctx: Context (may be NULL).
 * Returns: Width in cells, or 0 if ctx is NULL.
 * Thread Safety: Safe to call from any thread (uses atomic load).
 */
int noctui_width(const noctuiCtx *ctx)
{
    return ctx ? atomic_load(&((noctuiCtx *)ctx)->cols) : 0;
}

/* Return the current terminal height in character cells.
 *
 * Parameters:
 *   ctx: Context (may be NULL).
 * Returns: Height in cells, or 0 if ctx is NULL.
 * Thread Safety: Safe to call from any thread (uses atomic load).
 */
int noctui_height(const noctuiCtx *ctx)
{
    return ctx ? atomic_load(&((noctuiCtx *)ctx)->rows) : 0;
}

/* Return whether the terminal supports 24-bit true colour.
 *
 * Parameters:
 *   ctx: Context (may be NULL).
 * Returns: 1 if true colour is supported, 0 otherwise.
 * Thread Safety: Safe to call from any thread.
 */
int noctui_has_truecolor(const noctuiCtx *ctx)
{
    return ctx && (ctx->caps & NOCTUI_CAP_TRUECOLOR) ? 1 : 0;
}

/* Return whether the terminal supports the 256-colour palette.
 *
 * Parameters:
 *   ctx: Context (may be NULL).
 * Returns: 1 if 256-colour is supported, 0 otherwise.
 * Thread Safety: Safe to call from any thread.
 */
int noctui_has_256color(const noctuiCtx *ctx)
{
    return ctx && (ctx->caps & NOCTUI_CAP_256COLOR) ? 1 : 0;
}

/* ── Public API: rendering ────────────────────────────────── */

/* Clear the back buffer by resetting every cell to its default
 * state (space character, no attributes).
 *
 * Parameters:
 *   ctx: Context (may be NULL).
 * Thread Safety: Only safe to call from the render thread.
 */
void noctui_clear(noctuiCtx *ctx)
{
    if (!ctx) return;
    for (size_t i = 0; i < ctx->buf_len; i++)
        setDefaultCell(&ctx->back[i]);
}

/* Present the back buffer to the terminal.
 *
 * This function:
 *   1. Checks for pending SIGWINCH and reallocates buffers if
 *      necessary, calling the user's resize callback.
 *   2. Diffs the back buffer against the front buffer, emitting
 *      ANSI escape sequences only for cells that changed (and the
 *      cursor movements to reach them).
 *   3. Flushes the accumulated escape sequences to stdout via a
 *      single write(2) syscall.
 *   4. Copies the back buffer to the front buffer (commit).
 *   5. Applies FPS limiting (nanosleep if the frame completed
 *      ahead of schedule).
 *
 * Parameters:
 *   ctx: Context (must not be NULL).
 * Returns: NOCTUI_OK on success,
 *          NOCTUI_ERR_OVERFLOW if output buffer capacity exceeded,
 *          NOCTUI_ERR_IO on write failure.
 * Thread Safety: Only safe to call from the render thread.
 * Example:
 *   noctui_clear(ctx);
 *   noctui_put_cell(ctx, 0, 0, 'X', 0);
 *   int err = noctui_present(ctx);
 */
int noctui_present(noctuiCtx *ctx)
{
    if (!ctx) return -1;

    /* Handle pending resize */
    if (ctx->resize_pending) {
        ctx->resize_pending = 0;
        int cols = 80, rows = 24;
        if (noctui__get_term_size(&cols, &rows) == 0) {
            if (cols < 1) cols = 80;
            if (rows < 1) rows = 24;
            if (cols > NOCTUI_MAX_COLS) cols = NOCTUI_MAX_COLS;
            if (rows > NOCTUI_MAX_ROWS) rows = NOCTUI_MAX_ROWS;
            allocateBuffers(ctx, cols, rows);
            memset(ctx->back, 0,
                   ctx->buf_len * sizeof(NoctuiCell));
            if (ctx->resize_cb)
                ctx->resize_cb(cols, rows, ctx->resize_cb_user);
        }
    }

    /* Diff back buffer against front buffer, emit changed cells */
    size_t n = ctx->buf_len;
    ctx->out_len = 0;

    int last_row = -1, last_col = -1;
    NoctuiAttr last_attr = 0;

    for (size_t i = 0; i < n; i++) {
        NoctuiCell *b = &ctx->back[i];
        NoctuiCell *f = &ctx->front[i];

        if (b->cp == f->cp && b->attr == f->attr)
            continue;

        int row = (int)(i / (size_t)atomic_load(&ctx->cols));
        int col = (int)(i % (size_t)atomic_load(&ctx->cols));

        if (row != last_row || col != last_col + 1) {
            if (outMoveCursor(ctx, col, row) < 0)
                return NOCTUI_ERR_OVERFLOW;
        }

        if (b->attr != last_attr) {
            if (outSetAttr(ctx, b->attr) < 0)
                return NOCTUI_ERR_OVERFLOW;
            last_attr = b->attr;
        }

        if (outWriteCodepoint(ctx, b->cp) < 0)
            return NOCTUI_ERR_OVERFLOW;

        last_row = row;
        last_col = col;
    }

    /* Flush to terminal */
    if (ctx->out_len > 0) {
        ssize_t w = write(STDOUT_FILENO, ctx->out_buf,
                          ctx->out_len);
        if (w < 0 || (size_t)w != ctx->out_len)
            return NOCTUI_ERR_IO;
    }

    /* Commit: front buffer now matches back buffer */
    memcpy(ctx->front, ctx->back, n * sizeof(NoctuiCell));

    /* FPS limiting */
    if (ctx->fps_limit > 0) {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        long interval_ns = 1000000000L / (long)ctx->fps_limit;
        long elapsed = (now.tv_sec
                        - ctx->last_frame_time.tv_sec) * 1000000000L
                     + (now.tv_nsec
                        - ctx->last_frame_time.tv_nsec);
        if (elapsed < interval_ns) {
            struct timespec sleep;
            sleep.tv_sec = 0;
            sleep.tv_nsec = interval_ns - elapsed;
            nanosleep(&sleep, NULL);
        }
        clock_gettime(CLOCK_MONOTONIC, &ctx->last_frame_time);
    }

    return NOCTUI_OK;
}

/* Invalidate the entire front buffer so the next present()
 * redraws every cell (full-frame emit).
 *
 * Use this when the terminal state may have been corrupted
 * (e.g., after receiving a signal that wrote to the screen).
 *
 * Parameters:
 *   ctx: Context (may be NULL).
 * Thread Safety: Only safe to call from the render thread.
 */
void noctui_invalidate(noctuiCtx *ctx)
{
    if (!ctx) return;
    memset(ctx->front, 0, ctx->buf_len * sizeof(NoctuiCell));
}

/* Set the target frame-rate limit.
 *
 * Parameters:
 *   ctx: Context (may be NULL).
 *   fps: Frames per second target (0 = unlimited).
 * Thread Safety: Only safe to call from the render thread.
 */
void noctui_set_fps_limit(noctuiCtx *ctx, unsigned int fps)
{
    if (ctx) ctx->fps_limit = fps;
}

/* ── Public API: drawing primitives ───────────────────────── */

/* Return a pointer to the cell at (x, y) in the back buffer,
 * or NULL if the coordinates are out of bounds.
 *
 * Parameters:
 *   ctx: Context (must not be NULL).
 *   x:   Column (0-based).
 *   y:   Row (0-based).
 * Returns: Pointer to the NoctuiCell, or NULL if out of bounds.
 * Thread Safety: Only safe to call from the render thread.
 */
static NoctuiCell *cellAt(noctuiCtx *ctx, int x, int y)
{
    int cols = atomic_load(&ctx->cols);
    int rows = atomic_load(&ctx->rows);
    if (x < 0 || x >= cols || y < 0 || y >= rows)
        return NULL;
    return &ctx->back[(size_t)y * (size_t)cols + (size_t)x];
}

/* Place a single codepoint at (x, y) with the given attributes
 * in the back buffer.
 *
 * If the codepoint is East Asian Wide (two columns), this function
 * also marks the next cell as a wide-character continuation (cp=0,
 * width=0) so the renderer handles it correctly.
 *
 * Parameters:
 *   ctx:  Context (may be NULL).
 *   x:    Column (0-based).
 *   y:    Row (0-based).
 *   cp:   Unicode codepoint.
 *   attr: Attribute value (see noctui_attr_* constructors).
 * Thread Safety: Only safe to call from the render thread.
 * Example:
 *   noctui_put_cell(ctx, 5, 3, 0x2605, attr);  // ★
 */
void noctui_put_cell(noctuiCtx *ctx, int x, int y,
                     uint32_t cp, NoctuiAttr attr)
{
    if (!ctx) return;
    NoctuiCell *c = cellAt(ctx, x, y);
    if (!c) return;
    c->cp = cp;
    c->attr = attr;
    c->width = 1;

    if (isWideCp(cp)) {
        c->width = 2;
        NoctuiCell *next = cellAt(ctx, x + 1, y);
        if (next) {
            next->cp = 0;
            next->attr = attr;
            next->width = 0;
        }
    }
}

/* Write a UTF-8 string (bounded length) into the back buffer at
 * (x, y) with the given attributes.
 *
 * The function decodes the string incrementally and handles
 * wide characters.  Writing stops at the first NUL byte or when
 * the end of the row is reached.
 *
 * Parameters:
 *   ctx:  Context (may be NULL).
 *   x:    Starting column (0-based).
 *   y:    Row (0-based).
 *   str:  UTF-8 encoded string.
 *   n:    Maximum number of bytes to consume.
 *   attr: Attribute value.
 * Returns: The number of columns consumed (advance for next write).
 * Thread Safety: Only safe to call from the render thread.
 * Example:
 *   noctui_put_str_n(ctx, 0, 0, "Hello", 5, attr);
 */
int noctui_put_str_n(noctuiCtx *ctx, int x, int y,
                     const char *str, size_t n, NoctuiAttr attr)
{
    if (!ctx || !str) return 0;
    int cols = atomic_load(&ctx->cols);
    int consumed = 0;
    Utf8Decoder dec;
    utf8DecoderInit(&dec);

    for (size_t i = 0; i < n && (x + consumed) < cols; i++) {
        unsigned char ch = (unsigned char)str[i];
        if (ch == 0) break;
        if (utf8DecoderFeed(&dec, ch)) {
            noctui_put_cell(ctx, x + consumed, y, dec.cp, attr);
            consumed += isWideCp(dec.cp) ? 2 : 1;
        }
    }
    return consumed;
}

/* Write a NUL-terminated UTF-8 string into the back buffer at
 * (x, y) with the given attributes.
 *
 * Parameters:
 *   ctx:  Context (may be NULL).
 *   x:    Starting column (0-based).
 *   y:    Row (0-based).
 *   str:  NUL-terminated UTF-8 string (may be NULL).
 *   attr: Attribute value.
 * Returns: The number of columns consumed.
 * Thread Safety: Only safe to call from the render thread.
 */
int noctui_put_str(noctuiCtx *ctx, int x, int y,
                   const char *str, NoctuiAttr attr)
{
    if (!str) return 0;
    return noctui_put_str_n(ctx, x, y, str, strlen(str), attr);
}

/* Lookup table for box-drawing characters indexed by style.
 * Each row: [NW,  H, NE,  V, SW,  V, SE]
 *           tl, hor, tr, vert, bl, br
 * Styles: 0=light, 1=heavy, 2=rounded, 3=double-line */
static const uint32_t box_chars[4][6] = {
    { 0x250C, 0x2500, 0x2510, 0x2502, 0x2514, 0x2518 },
    { 0x2554, 0x2550, 0x2557, 0x2551, 0x255A, 0x255D },
    { 0x256D, 0x2500, 0x256E, 0x2502, 0x2570, 0x256F },
    { 0x250F, 0x2501, 0x2513, 0x2503, 0x2517, 0x251B },
};

/* Draw a box with the given style and attributes.
 * The box occupies (w x h) cells starting at (x, y).
 *
 * Parameters:
 *   ctx:   Context (may be NULL).
 *   x:     Top-left column (0-based).
 *   y:     Top-left row (0-based).
 *   w:     Width in cells (minimum 2).
 *   h:     Height in cells (minimum 2).
 *   style: Box style (NOCTUI_BOX_*).
 *   attr:  Attribute value.
 * Thread Safety: Only safe to call from the render thread.
 */
void noctui_draw_box(noctuiCtx *ctx, int x, int y,
                     int w, int h,
                     NoctuiBoxStyle style, NoctuiAttr attr)
{
    if (!ctx || w < 2 || h < 2) return;
    unsigned int s = style < 4 ? (unsigned int)style : 0;
    const uint32_t *c = box_chars[s];

    noctui_put_cell(ctx, x,     y,     c[0], attr);
    noctui_put_cell(ctx, x+w-1, y,     c[2], attr);
    noctui_put_cell(ctx, x,     y+h-1, c[4], attr);
    noctui_put_cell(ctx, x+w-1, y+h-1, c[5], attr);

    for (int i = 1; i < w - 1; i++) {
        noctui_put_cell(ctx, x + i, y,     c[1], attr);
        noctui_put_cell(ctx, x + i, y+h-1, c[1], attr);
    }

    for (int i = 1; i < h - 1; i++) {
        noctui_put_cell(ctx, x,     y + i, c[3], attr);
        noctui_put_cell(ctx, x+w-1, y + i, c[3], attr);
    }
}

/* Fill a rectangle with a single codepoint and attributes.
 *
 * Parameters:
 *   ctx:  Context (may be NULL).
 *   x:    Top-left column.
 *   y:    Top-left row.
 *   w:    Width in cells.
 *   h:    Height in cells.
 *   cp:   Unicode codepoint to fill with.
 *   attr: Attribute value.
 * Thread Safety: Only safe to call from the render thread.
 */
void noctui_fill_rect(noctuiCtx *ctx, int x, int y,
                      int w, int h,
                      uint32_t cp, NoctuiAttr attr)
{
    if (!ctx) return;
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++)
            noctui_put_cell(ctx, x + i, y + j, cp, attr);
}

/* Horizontal line characters indexed by style.
 * 0=light, 1=heavy, 2=thick, 3=dashed */
static const uint32_t hline_chars[4] = {
    0x2500, 0x2550, 0x2501, 0x2504
};
/* Vertical line characters indexed by style. */
static const uint32_t vline_chars[4] = {
    0x2502, 0x2551, 0x2503, 0x2506
};

/* Draw a horizontal line starting at (x, y).
 *
 * Parameters:
 *   ctx:   Context (may be NULL).
 *   x:     Starting column (0-based).
 *   y:     Row (0-based).
 *   len:   Length in cells.
 *   style: Line style (NOCTUI_LINE_*).
 *   attr:  Attribute value.
 * Thread Safety: Only safe to call from the render thread.
 */
void noctui_draw_hline(noctuiCtx *ctx, int x, int y, int len,
                       NoctuiLineStyle style, NoctuiAttr attr)
{
    if (!ctx) return;
    unsigned int s = style < 4 ? (unsigned int)style : 0;
    uint32_t ch = hline_chars[s];
    for (int i = 0; i < len; i++)
        noctui_put_cell(ctx, x + i, y, ch, attr);
}

/* Draw a vertical line starting at (x, y).
 *
 * Parameters:
 *   ctx:   Context (may be NULL).
 *   x:     Column (0-based).
 *   y:     Starting row (0-based).
 *   len:   Length in cells.
 *   style: Line style (NOCTUI_LINE_*).
 *   attr:  Attribute value.
 * Thread Safety: Only safe to call from the render thread.
 */
void noctui_draw_vline(noctuiCtx *ctx, int x, int y, int len,
                       NoctuiLineStyle style, NoctuiAttr attr)
{
    if (!ctx) return;
    unsigned int s = style < 4 ? (unsigned int)style : 0;
    uint32_t ch = vline_chars[s];
    for (int i = 0; i < len; i++)
        noctui_put_cell(ctx, x, y + i, ch, attr);
}

/* Scroll a rectangular region of the back buffer by n lines.
 *
 * Lines scrolled in from the opposite direction are filled with
 * default (empty) cells.
 *
 * Parameters:
 *   ctx:       Context (may be NULL).
 *   x:         Region left column.
 *   y:         Region top row.
 *   w:         Region width.
 *   h:         Region height.
 *   n:         Number of lines to scroll (clamped to h).
 *   direction: NOCTUI_SCROLL_UP or NOCTUI_SCROLL_DOWN.
 * Thread Safety: Only safe to call from the render thread.
 * Example:
 *   noctui_scroll_region(ctx, 0, 0, 80, 24, 1,
 *                        NOCTUI_SCROLL_UP);
 */
void noctui_scroll_region(noctuiCtx *ctx, int x, int y,
                          int w, int h,
                          int n, NoctuiScrollDir direction)
{
    if (!ctx || n <= 0) return;
    int cols = atomic_load(&ctx->cols);
    int rows = atomic_load(&ctx->rows);
    if (x < 0 || y < 0 || w < 1 || h < 1) return;
    if (x + w > cols || y + h > rows) return;

    if (direction == NOCTUI_SCROLL_UP) {
        int move = n < h ? n : h;
        for (int r = y; r < y + h - move; r++) {
            for (int c = x; c < x + w; c++) {
                size_t dst = (size_t)r * (size_t)cols + (size_t)c;
                size_t src = (size_t)(r + move) * (size_t)cols
                           + (size_t)c;
                ctx->back[dst] = ctx->back[src];
            }
        }
        for (int r = y + h - move; r < y + h; r++) {
            for (int c = x; c < x + w; c++) {
                size_t idx = (size_t)r * (size_t)cols + (size_t)c;
                setDefaultCell(&ctx->back[idx]);
            }
        }
    } else {
        int move = n < h ? n : h;
        for (int r = y + h - 1; r >= y + move; r--) {
            for (int c = x; c < x + w; c++) {
                size_t dst = (size_t)r * (size_t)cols + (size_t)c;
                size_t src = (size_t)(r - move) * (size_t)cols
                           + (size_t)c;
                ctx->back[dst] = ctx->back[src];
            }
        }
        for (int r = y; r < y + move; r++) {
            for (int c = x; c < x + w; c++) {
                size_t idx = (size_t)r * (size_t)cols + (size_t)c;
                setDefaultCell(&ctx->back[idx]);
            }
        }
    }
}

/* ── Public API: attribute constructors ───────────────────── */

/* Build a NoctuiAttr with 24-bit RGB foreground and background
 * colours.
 *
 * If the terminal does not support true colour, falls back to
 * the nearest ANSI-256 palette entry for both foreground and
 * background.
 *
 * Parameters:
 *   ctx:       Context (used for capability detection; may be NULL).
 *   fr,fg,fb:  Foreground RGB components (0-255).
 *   br,bg,bb:  Background RGB components (0-255).
 *   text_attrs: Bitmask of NOCTUI_ATTR_* flags.
 * Returns: Attribute value suitable for drawing functions.
 * Thread Safety: Safe to call from any thread.
 * Example:
 *   NoctuiAttr a = noctui_attr_rgb(ctx,
 *       255, 255, 255,   // white foreground
 *       0,   0,   0,     // black background
 *       NOCTUI_ATTR_BOLD);
 */
NoctuiAttr noctui_attr_rgb(const noctuiCtx *ctx,
                            uint8_t fr, uint8_t fg, uint8_t fb,
                            uint8_t br, uint8_t bg, uint8_t bb,
                            uint8_t text_attrs)
{
    NoctuiAttr attr = text_attrs;

    if (ctx && (ctx->caps & NOCTUI_CAP_TRUECOLOR)) {
        attr |= NOCTUI_CM_RGB_FG | NOCTUI_CM_RGB_BG;
        attr |= (NoctuiAttr)fr << 40;
        attr |= (NoctuiAttr)fg << 48;
        attr |= (NoctuiAttr)fb << 56;
        attr |= (NoctuiAttr)br << 16;
        attr |= (NoctuiAttr)bg << 24;
        attr |= (NoctuiAttr)bb << 32;
    } else {
        int fgi = rgbToAnsi256(fr, fg, fb);
        int bgi = rgbToAnsi256(br, bg, bb);
        attr |= NOCTUI_CM_256_FG | NOCTUI_CM_256_BG;
        attr |= (NoctuiAttr)(uint8_t)fgi << 40;
        attr |= (NoctuiAttr)(uint8_t)bgi << 16;
    }

    return attr;
}

/* Build a NoctuiAttr using ANSI-256 palette indices.
 *
 * Parameters:
 *   fg_idx:    Foreground palette index (0-255).
 *   bg_idx:    Background palette index (0-255).
 *   text_attrs: Bitmask of NOCTUI_ATTR_* flags.
 * Returns: Attribute value suitable for drawing functions.
 * Thread Safety: Safe to call from any thread.
 * Example:
 *   NoctuiAttr a = noctui_attr_256(196, 0, 0);  // red on black
 */
NoctuiAttr noctui_attr_256(uint8_t fg_idx, uint8_t bg_idx,
                            uint8_t text_attrs)
{
    NoctuiAttr attr = text_attrs;
    attr |= NOCTUI_CM_256_FG | NOCTUI_CM_256_BG;
    attr |= (NoctuiAttr)fg_idx << 40;
    attr |= (NoctuiAttr)bg_idx << 16;
    return attr;
}

/* Build a NoctuiAttr that uses the terminal's default colours.
 *
 * Parameters:
 *   text_attrs: Bitmask of NOCTUI_ATTR_* flags.
 * Returns: Attribute value suitable for drawing functions.
 * Thread Safety: Safe to call from any thread.
 * Example:
 *   NoctuiAttr a = noctui_attr_default(NOCTUI_ATTR_UNDERLINE);
 */
NoctuiAttr noctui_attr_default(uint8_t text_attrs)
{
    NoctuiAttr attr = text_attrs;
    attr |= NOCTUI_CM_DEFAULT_FG | NOCTUI_CM_DEFAULT_BG;
    return attr;
}

/* ── Public API: input ────────────────────────────────────── */

/* Poll for a single input event without blocking.
 *
 * Parameters:
 *   ctx: Context (may be NULL).
 *   ev:  Out-parameter for the event (must not be NULL).
 * Returns: 1 if an event was dequeued, 0 if no event is available.
 * Thread Safety: Safe to call from any thread (consumer side of
 *   lock-free ring buffer).
 * Example:
 *   NoctuiEvent ev;
 *   while (noctui_poll_event(ctx, &ev)) {
 *       // handle ev
 *   }
 */
int noctui_poll_event(noctuiCtx *ctx, NoctuiEvent *ev)
{
    if (!ctx || !ev) return 0;
    size_t tail = atomic_load(&ctx->ev_tail);
    size_t head = atomic_load(&ctx->ev_head);
    if (tail == head) return 0;
    *ev = ctx->ev_ring[tail];
    atomic_store(&ctx->ev_tail, (tail + 1) % ctx->ev_cap);
    return 1;
}

/* Wait for an input event, optionally with a timeout.
 *
 * If the input thread has not been started yet, this function
 * starts it.  The thread runs until the context is destroyed.
 *
 * Parameters:
 *   ctx:        Context (may be NULL).
 *   ev:         Out-parameter for the event.
 *   timeout_ms: Maximum wait in milliseconds,
 *               or -1 to block indefinitely.
 * Returns: 1 if an event was received,
 *          0 on timeout,
 *         -1 on error.
 * Thread Safety: Only safe to call from one consumer thread.
 * Example:
 *   NoctuiEvent ev;
 *   if (noctui_wait_event(ctx, &ev, 100) == 1) {
 *       // handle ev
 *   }
 */
int noctui_wait_event(noctuiCtx *ctx, NoctuiEvent *ev,
                      int timeout_ms)
{
    if (!ctx || !ev) return -1;

    if (!atomic_exchange(&ctx->input_running, 1)) {
        if (pthread_create(&ctx->input_tid, NULL,
                           inputThreadFn, ctx) != 0) {
            atomic_store(&ctx->input_running, 0);
            return -1;
        }
    }

    int elapsed = 0;
    while (timeout_ms < 0 || elapsed < timeout_ms) {
        if (noctui_poll_event(ctx, ev))
            return 1;
        if (timeout_ms >= 0) {
            if (elapsed >= timeout_ms) return 0;
            struct timespec ts = {0, 1000000L};
            nanosleep(&ts, NULL);
            elapsed++;
        } else {
            struct timespec ts = {0, 1000000L};
            nanosleep(&ts, NULL);
        }
    }
    return 0;
}

/* Enable mouse event reporting.  Uses SGR encoding (1006) +
 * basic button events (1000).  Optionally enables motion and
 * drag reporting.
 *
 * Parameters:
 *   ctx:  Context (may be NULL).
 *   mode: Bitmask of NOCTUI_MOUSE_* flags.
 * Thread Safety: Only safe to call from the render thread.
 * Example:
 *   noctui_enable_mouse(ctx, NOCTUI_MOUSE_DRAG);
 */
void noctui_enable_mouse(noctuiCtx *ctx, uint8_t mode)
{
    if (!ctx) return;
    (void)mode;
    write(STDOUT_FILENO, "\033[?1006h\033[?1000h", 14);
    if (mode & NOCTUI_MOUSE_DRAG)
        write(STDOUT_FILENO, "\033[?1002h", 8);
    if (mode & NOCTUI_MOUSE_MOVE)
        write(STDOUT_FILENO, "\033[?1003h", 8);
}

/* Disable all mouse event reporting.
 *
 * Parameters:
 *   ctx: Context (may be NULL).
 * Thread Safety: Only safe to call from the render thread.
 */
void noctui_disable_mouse(noctuiCtx *ctx)
{
    if (!ctx) return;
    write(STDOUT_FILENO,
          "\033[?1006l\033[?1000l\033[?1002l\033[?1003l", 28);
}

/* Enable focus in/out event reporting.
 *
 * Parameters:
 *   ctx: Context (may be NULL).
 * Thread Safety: Only safe to call from the render thread.
 */
void noctui_enable_focus_events(noctuiCtx *ctx)
{
    if (!ctx) return;
    write(STDOUT_FILENO, "\033[?1004h", 8);
}

/* Disable focus in/out event reporting.
 *
 * Parameters:
 *   ctx: Context (may be NULL).
 * Thread Safety: Only safe to call from the render thread.
 */
void noctui_disable_focus_events(noctuiCtx *ctx)
{
    if (!ctx) return;
    write(STDOUT_FILENO, "\033[?1004l", 8);
}

/* Enable bracketed paste mode.
 *
 * Parameters:
 *   ctx: Context (may be NULL).
 * Thread Safety: Only safe to call from the render thread.
 */
void noctui_enable_bracketed_paste(noctuiCtx *ctx)
{
    if (!ctx) return;
    write(STDOUT_FILENO, "\033[?2004h", 8);
}

/* Disable bracketed paste mode.
 *
 * Parameters:
 *   ctx: Context (may be NULL).
 * Thread Safety: Only safe to call from the render thread.
 */
void noctui_disable_bracketed_paste(noctuiCtx *ctx)
{
    if (!ctx) return;
    write(STDOUT_FILENO, "\033[?2004l", 8);
}

/* ── Public API: utilities ────────────────────────────────── */

/* Return a human-readable string describing a NocTUI error code.
 *
 * Parameters:
 *   err: Error code (NOCTUI_ERR_* or NOCTUI_OK).
 * Returns: A static NUL-terminated string.
 * Thread Safety: Safe to call from any thread.
 * Example:
 *   fprintf(stderr, "noctui error: %s\n",
 *           noctui_strerror(ret));
 */
const char *noctui_strerror(int err)
{
    switch (err) {
    case NOCTUI_OK:           return "No error";
    case NOCTUI_ERR_NOMEM:    return "Out of memory";
    case NOCTUI_ERR_NOT_A_TTY: return "Not a terminal";
    case NOCTUI_ERR_TERMIOS:  return "Terminal I/O error";
    case NOCTUI_ERR_IO:       return "I/O error";
    case NOCTUI_ERR_THREAD:   return "Thread error";
    case NOCTUI_ERR_OVERFLOW: return "Output buffer overflow";
    case NOCTUI_ERR_INVALID:  return "Invalid argument";
    default:                  return "Unknown error";
    }
}

/* Set the debug log file pointer.  All internal diagnostic
 * messages are written to this file.
 *
 * Parameters:
 *   ctx: Context (may be NULL).
 *   fp:  FILE pointer to log to (may be NULL to disable logging).
 * Thread Safety: Only safe to call from the render thread.
 */
void noctui_set_log(noctuiCtx *ctx, FILE *fp)
{
    if (ctx) ctx->log_fp = fp;
}

/* Set the terminal window title.
 * Strips control characters from the title string for safety.
 *
 * Parameters:
 *   ctx: Context (may be NULL).
 *   str: Title string (NUL-terminated, may be NULL).
 * Thread Safety: Only safe to call from the render thread.
 * Example:
 *   noctui_set_title(ctx, "My Application");
 */
void noctui_set_title(noctuiCtx *ctx, const char *str)
{
    if (!ctx || !str) return;
    char safe[256];
    size_t j = 0;
    for (const char *p = str; *p && j < sizeof(safe) - 1; p++) {
        unsigned char ch = (unsigned char)*p;
        if (ch < 0x20 || ch == 0x7F || (ch >= 0x80 && ch <= 0x9F))
            continue;
        safe[j++] = *p;
    }
    safe[j] = '\0';
    if (j > 0) {
        write(STDOUT_FILENO, "\033]2;", 4);
        write(STDOUT_FILENO, safe, j);
        write(STDOUT_FILENO, "\007", 1);
    }
}

/* Set a callback that fires on terminal resize (SIGWINCH).
 * The callback receives the new dimensions and a user pointer.
 *
 * Parameters:
 *   ctx: Context (may be NULL).
 *   fn:  Callback function (may be NULL to clear).
 *   user: User data passed to the callback.
 * Thread Safety: The callback is invoked from the render thread
 *   during noctui_present().
 * Example:
 *   void on_resize(int cols, int rows, void *user) {
 *       (void)user;
 *       // re-layout UI
 *   }
 *   noctui_set_resize_callback(ctx, on_resize, NULL);
 */
void noctui_set_resize_callback(noctuiCtx *ctx,
                                NoctuiResizeFn fn, void *user)
{
    if (!ctx) return;
    ctx->resize_cb = fn;
    ctx->resize_cb_user = user;
}

/* Set or clear a context flag.
 *
 * Flags are defined by the NOCTUI_FLAG_* constants.
 * Currently available: NOCTUI_FLAG_NO_ALT_SCREEN.
 *
 * Parameters:
 *   ctx:  Context (may be NULL).
 *   flag: Flag bitmask to modify.
 *   val:  1 to set, 0 to clear.
 * Thread Safety: Only safe to call before noctui_init() or from
 *   the render thread.
 * Example:
 *   noctui_set_flag(ctx, NOCTUI_FLAG_NO_ALT_SCREEN, 1);
 */
void noctui_set_flag(noctuiCtx *ctx, uint32_t flag, int val)
{
    if (!ctx) return;
    if (val)
        ctx->flags |= flag;
    else
        ctx->flags &= ~flag;
}
