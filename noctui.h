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
 * ---------------------------------------------------------------------------------
 *
 * NocTUI is a lightweight, embeddable C library for building Terminal User
 * Interfaces.  It provides a rendering engine with double-buffer screen
 * diffing, raw terminal input processing, and a Unicode-aware drawing API.
 *
 * Design priorities (strict order):
 *   1. Correctness   — The terminal is never left in a broken state.
 *   2. Performance   — Zero heap allocations in the main render loop.
 *   3. Portability   — POSIX (Linux, macOS) via termios, Windows via VTP.
 *   4. Safety        — No unbounded string functions, no UB in public API.
 *   5. Simplicity    — Narrow, orthogonal public API surface.
 *
 * Example usage:
 *
 *     noctuiCtx *ctx = noctui_init();
 *     if (!ctx) { perror("noctui_init"); return 1; }
 *
 *     noctui_set_fps_limit(ctx, 60);
 *
 *     int running = 1;
 *     NoctuiEvent ev;
 *
 *     while (running) {
 *         while (noctui_poll_event(ctx, &ev)) {
 *             if (ev.type == NOCTUI_EV_KEY &&
 *                 ev.data.key.key == NOCTUI_KEY_ESCAPE)
 *                 running = 0;
 *         }
 *         noctui_clear(ctx);
 *         noctui_put_str(ctx, 0, 0, "Hello", defaultAttr);
 *         noctui_present(ctx);
 *     }
 *     noctui_destroy(ctx);
 */
#ifndef NOCTUI_H
#define NOCTUI_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ── Version ──────────────────────────────────────────────── */

/* The version is encoded as MAJOR*10000 + MINOR*100 + PATCH for
 * compile-time comparisons via NOCTUI_VERSION_CHECK(). */
#define NOCTUI_VERSION_MAJOR  0
#define NOCTUI_VERSION_MINOR  1
#define NOCTUI_VERSION_PATCH  0

#define NOCTUI_VERSION \
    ((NOCTUI_VERSION_MAJOR * 10000) \
   + (NOCTUI_VERSION_MINOR *   100) \
   + (NOCTUI_VERSION_PATCH))

/* Return non-zero if the library version is >= (maj,min,pat). */
#define NOCTUI_VERSION_CHECK(maj, min, pat) \
    (NOCTUI_VERSION >= ((maj)*10000 + (min)*100 + (pat)))

#define NOCTUI_VERSION_STRING "0.1.0"

/* ── Opaque context ───────────────────────────────────────── */

/* All library state is stored in an opaque noctuiCtx struct. */
typedef struct noctuiCtx noctuiCtx;

/* ── Attribute and colour type ────────────────────────────── */

/* A 64-bit descriptor encoding text attributes and foreground/
 * background colours in one word.  Layout:
 *
 *   Bits 63–40  Foreground RGB or palette index
 *   Bits 39–16  Background RGB or palette index
 *   Bits 15–8   Colour-mode flags (NOCTUI_CM_*)
 *   Bits  7–0   Text-attribute flags (NOCTUI_ATTR_*)       */
typedef uint64_t NoctuiAttr;

/* Text attribute flags (bits 7–0 of NoctuiAttr) */
#define NOCTUI_ATTR_NONE       0x00
#define NOCTUI_ATTR_BOLD       0x01
#define NOCTUI_ATTR_DIM        0x02
#define NOCTUI_ATTR_ITALIC     0x04
#define NOCTUI_ATTR_UNDERLINE  0x08
#define NOCTUI_ATTR_BLINK      0x10
#define NOCTUI_ATTR_REVERSE    0x20
#define NOCTUI_ATTR_INVISIBLE  0x40
#define NOCTUI_ATTR_STRIKE     0x80

/* Colour-mode flags (bits 15–8 of NoctuiAttr) */
#define NOCTUI_CM_DEFAULT_FG   0x0100
#define NOCTUI_CM_DEFAULT_BG   0x0200
#define NOCTUI_CM_256_FG       0x0400
#define NOCTUI_CM_256_BG       0x0800
#define NOCTUI_CM_RGB_FG       0x1000
#define NOCTUI_CM_RGB_BG       0x2000

/* Internal capability flags (not part of NoctuiAttr) */
#define NOCTUI_CAP_TRUECOLOR   (1u << 0)
#define NOCTUI_CAP_256COLOR    (1u << 1)

/* Named ANSI-16 colour indices 0–7; bright variant = index + 8 */
#define NOCTUI_BLACK     0
#define NOCTUI_RED       1
#define NOCTUI_GREEN     2
#define NOCTUI_YELLOW    3
#define NOCTUI_BLUE      4
#define NOCTUI_MAGENTA   5
#define NOCTUI_CYAN      6
#define NOCTUI_WHITE     7

/* ── Geometry types ───────────────────────────────────────── */

/* A single (column, row) coordinate, both 0-based. */
typedef struct { int16_t x; int16_t y; } NoctuiPos;

/* A (width x height) rectangle with origin at (x, y). */
typedef struct { int16_t x, y, w, h; } NoctuiRect;

/* ── Box / line style ─────────────────────────────────────── */

/* Selector for the Unicode box-drawing character set used by
 * noctui_draw_box(). */
typedef enum {
    NOCTUI_BOX_SINGLE = 0,  /* ┌ ─ ┐ │ └ ┘ */
    NOCTUI_BOX_DOUBLE,      /* ╔ ═ ╗ ║ ╚ ╝ */
    NOCTUI_BOX_ROUNDED,     /* ╭ ─ ╮ │ ╰ ╯ */
    NOCTUI_BOX_HEAVY        /* ┏ ━ ┓ ┃ ┗ ┛ */
} NoctuiBoxStyle;

/* Selector for the line character set used by noctui_draw_hline()
 * and noctui_draw_vline(). */
typedef enum {
    NOCTUI_LINE_SINGLE = 0, /* ─ / │ */
    NOCTUI_LINE_DOUBLE,     /* ═ / ║ */
    NOCTUI_LINE_HEAVY,      /* ━ / ┃ */
    NOCTUI_LINE_DASHED      /* ┄ / ┆ */
} NoctuiLineStyle;

/* Direction for noctui_scroll_region(). */
typedef enum {
    NOCTUI_SCROLL_UP = 0,
    NOCTUI_SCROLL_DOWN
} NoctuiScrollDir;

/* ── Key codes ────────────────────────────────────────────── */

/* Named key values returned in NoctuiKeyEvent.key.
 * Printable ASCII and Unicode are delivered via the codepoint field
 * and key is set to NOCTUI_KEY_UNKNOWN. */
typedef enum {
    NOCTUI_KEY_UNKNOWN = 0,
    NOCTUI_KEY_ENTER,
    NOCTUI_KEY_BACKSPACE,
    NOCTUI_KEY_DELETE,
    NOCTUI_KEY_TAB,
    NOCTUI_KEY_ESCAPE,
    NOCTUI_KEY_UP,
    NOCTUI_KEY_DOWN,
    NOCTUI_KEY_LEFT,
    NOCTUI_KEY_RIGHT,
    NOCTUI_KEY_HOME,
    NOCTUI_KEY_END,
    NOCTUI_KEY_PAGE_UP,
    NOCTUI_KEY_PAGE_DOWN,
    NOCTUI_KEY_INSERT,
    NOCTUI_KEY_F1,  NOCTUI_KEY_F2,  NOCTUI_KEY_F3,  NOCTUI_KEY_F4,
    NOCTUI_KEY_F5,  NOCTUI_KEY_F6,  NOCTUI_KEY_F7,  NOCTUI_KEY_F8,
    NOCTUI_KEY_F9,  NOCTUI_KEY_F10, NOCTUI_KEY_F11, NOCTUI_KEY_F12,
} NoctuiKey;

/* ── Error codes ──────────────────────────────────────────── */

/* Returned by most library functions.  Use noctui_strerror() to
 * convert to a human-readable string. */
typedef enum {
    NOCTUI_OK             =  0,
    NOCTUI_ERR_NOMEM      = -1,  /* malloc/calloc/realloc failed */
    NOCTUI_ERR_NOT_A_TTY  = -2,  /* stdout is not a terminal */
    NOCTUI_ERR_TERMIOS    = -3,  /* tcgetattr / tcsetattr failed */
    NOCTUI_ERR_IO         = -4,  /* write(2) / read(2) failed */
    NOCTUI_ERR_THREAD     = -5,  /* pthread_create / join failed */
    NOCTUI_ERR_OVERFLOW   = -6,  /* output write buffer exhausted */
    NOCTUI_ERR_INVALID    = -7,  /* invalid parameter */
} NoctuiError;

/* ── Mouse button constants ───────────────────────────────── */

#define NOCTUI_BTN_NONE    0
#define NOCTUI_BTN_LEFT    1
#define NOCTUI_BTN_MIDDLE  2
#define NOCTUI_BTN_RIGHT   3

/* Mouse tracking mode flags for noctui_enable_mouse(). */
#define NOCTUI_MOUSE_CLICK   0x01  /* press/release events */
#define NOCTUI_MOUSE_DRAG    0x02  /* movement while button held */
#define NOCTUI_MOUSE_MOVE    0x04  /* all movement (high traffic) */
#define NOCTUI_MOUSE_SCROLL  0x08  /* wheel events */

/* ── Key modifier flags ───────────────────────────────────── */

/* Bitmask values stored in NoctuiKeyEvent.mods and
 * NoctuiMouseEvent.mods. */
#define NOCTUI_MOD_SHIFT  0x01
#define NOCTUI_MOD_CTRL   0x02
#define NOCTUI_MOD_ALT    0x04
#define NOCTUI_MOD_META   0x08

/* ── Event system ─────────────────────────────────────────── */

/* Discriminant for the NoctuiEvent tagged union. */
typedef enum {
    NOCTUI_EV_NONE = 0,
    NOCTUI_EV_KEY,        /* key press or release */
    NOCTUI_EV_MOUSE,       /* mouse button, motion, or wheel */
    NOCTUI_EV_RESIZE,      /* terminal resize completed */
    NOCTUI_EV_FOCUS_IN,    /* terminal gained focus */
    NOCTUI_EV_FOCUS_OUT,   /* terminal lost focus */
    NOCTUI_EV_PASTE_START, /* bracketed paste begin */
    NOCTUI_EV_PASTE_END,   /* bracketed paste end */
    NOCTUI_EV_ERROR
} NoctuiEventType;

/* A key-press event.
 *
 * codepoint — Unicode codepoint (0 for control/function keys).
 * key       — NoctuiKey enum value (NOCTUI_KEY_UNKNOWN for text).
 * mods      — Bitmask of NOCTUI_MOD_*. */
typedef struct {
    uint32_t    codepoint;
    uint16_t    key;
    uint8_t     mods;
} NoctuiKeyEvent;

/* A mouse event (requires mouse tracking to be enabled).
 *
 * button      — NOCTUI_BTN_* value.
 * mods        — Bitmask of NOCTUI_MOD_*.
 * action      — 0=press, 1=release, 2=motion.
 * scroll_delta — +1 up, -1 down (wheel only). */
typedef struct {
    int16_t     x, y;
    uint8_t     button;
    uint8_t     mods;
    uint8_t     action;
    int16_t     scroll_delta;
} NoctuiMouseEvent;

/* Emitted after SIGWINCH processing completes and buffers have
 * been reallocated. */
typedef struct {
    uint16_t    cols;
    uint16_t    rows;
} NoctuiResizeEvent;

/* Tagged union for all event types. */
typedef struct {
    NoctuiEventType type;
    union {
        NoctuiKeyEvent    key;
        NoctuiMouseEvent  mouse;
        NoctuiResizeEvent resize;
    } data;
} NoctuiEvent;

/* ── Resize callback ──────────────────────────────────────── */

/* Called after buffers have been reallocated following a resize,
 * with the new terminal dimensions and the user-data pointer. */
typedef void (*NoctuiResizeFn)(int cols, int rows, void *user);

/* ── Library flags ────────────────────────────────────────── */

/* Pass to noctui_set_flag(). */
#define NOCTUI_FLAG_NO_ALT_SCREEN (1u << 0)

/* ── Lifecycle ────────────────────────────────────────────── */

/* Initialise the library.
 *
 * Detects terminal capabilities (TERM, COLORTERM), allocates the
 * cell buffers and output write buffer, enables raw mode, hides the
 * cursor, registers atexit(3) and signal handlers (SIGINT, SIGTERM,
 * SIGSEGV, SIGWINCH), and enters the alternate screen buffer.
 *
 * Return value: heap-allocated noctuiCtx on success, NULL on failure
 * (errno is set by the failing system call).
 *
 * Thread safety: NOT thread-safe.  Call once from the main thread
 * before spawning any threads. */
noctuiCtx *noctui_init(void);

/* Destroy the context and restore the terminal.
 *
 * Stops the input thread (if running), frees all buffers, exits raw
 * mode, shows the cursor, and leaves the alternate screen buffer.
 *
 * After this call the context pointer is invalid.
 *
 * Thread safety: NOT thread-safe.  Must be called from the same
 * thread that called noctui_init(). */
void noctui_destroy(noctuiCtx *ctx);

/* Low-level raw-mode toggle.  Called by noctui_init() and
 * noctui_destroy(); only needed directly for suspend/resume
 * (SIGTSTP) handlers.
 *
 * Return 0 on success, -1 on failure (errno set). */
int  noctui_enter_raw_mode(noctuiCtx *ctx);

/* Restore the terminal to cooked mode.
 * Async-signal-safe. */
void noctui_exit_raw_mode(noctuiCtx *ctx);

/* ── Terminal queries ─────────────────────────────────────── */

/* Return the terminal width in columns, or 0 if ctx is NULL. */
int noctui_width(const noctuiCtx *ctx);

/* Return the terminal height in rows, or 0 if ctx is NULL. */
int noctui_height(const noctuiCtx *ctx);

/* Return 1 if the terminal supports 24-bit true colour. */
int noctui_has_truecolor(const noctuiCtx *ctx);

/* Return 1 if the terminal supports the ANSI-256 colour palette. */
int noctui_has_256color(const noctuiCtx *ctx);

/* ── Rendering ────────────────────────────────────────────── */

/* Reset the back buffer to default cells (space glyph, no
 * attributes).  Does NOT write to the terminal.
 *
 * Must be called at the start of each frame before drawing.
 * O(cols * rows). */
void noctui_clear(noctuiCtx *ctx);

/* Diff the back buffer against the front buffer and write only
 * the changed cells to the terminal.
 *
 * Builds ANSI escape sequences in the pre-allocated output buffer,
 * flushes with a single write(2), then updates the front buffer.
 * Also processes a pending SIGWINCH resize if the flag is set.
 *
 * Return 0 on success, or a negative NoctuiError code.
 *
 * Thread safety: NOT thread-safe.  Must be called from the render
 * thread. */
int noctui_present(noctuiCtx *ctx);

/* Mark the entire front buffer as dirty, forcing a full redraw
 * on the next noctui_present() call.
 *
 * Use after a terminal resize or external output corruption. */
void noctui_invalidate(noctuiCtx *ctx);

/* Set the maximum frame rate.  noctui_present() will sleep if the
 * frame completed faster than the target interval.
 *
 * Pass 0 to disable rate limiting.  Default: 60. */
void noctui_set_fps_limit(noctuiCtx *ctx, unsigned int fps);

/* ── Drawing primitives ───────────────────────────────────── */

/* Write a single styled cell at (x, y).
 *
 * x, y are 0-based column and row indices.  Out-of-bounds writes
 * are silently discarded (no UB, no crash).
 *
 * cp is a UTF-32 codepoint.  East Asian Wide characters occupy two
 * columns; the second cell is auto-filled with a zero placeholder.
 *
 * attr is a NoctuiAttr value built with one of the noctui_attr_*
 * constructors. */
void noctui_put_cell(noctuiCtx *ctx, int x, int y,
                     uint32_t cp, NoctuiAttr attr);

/* Write a NUL-terminated UTF-8 string starting at (x, y), clipping
 * at the right edge of the terminal.  No wrapping.
 *
 * Decodes UTF-8 codepoints and accounts for wide characters.
 * Malformed sequences are replaced with U+FFFD.  Embedded NUL bytes
 * terminate the string.
 *
 * Return the number of columns consumed. */
int noctui_put_str(noctuiCtx *ctx, int x, int y,
                   const char *str, NoctuiAttr attr);

/* Like noctui_put_str() but reads at most n bytes (safe for
 * non-NUL-terminated buffers). */
int noctui_put_str_n(noctuiCtx *ctx, int x, int y,
                     const char *str, size_t n, NoctuiAttr attr);

/* Draw a rectangular border using Unicode Box Drawing characters.
 *
 * style selects the character set (single, double, rounded, heavy).
 * The interior is NOT cleared (use noctui_fill_rect() for that). */
void noctui_draw_box(noctuiCtx *ctx, int x, int y,
                     int w, int h,
                     NoctuiBoxStyle style, NoctuiAttr attr);

/* Fill a rectangular region with a codepoint and attribute.
 * Useful for clearing sub-regions or painting background colour. */
void noctui_fill_rect(noctuiCtx *ctx, int x, int y,
                      int w, int h,
                      uint32_t cp, NoctuiAttr attr);

/* Draw a horizontal line of Box Drawing characters. */
void noctui_draw_hline(noctuiCtx *ctx, int x, int y, int len,
                       NoctuiLineStyle style, NoctuiAttr attr);

/* Draw a vertical line of Box Drawing characters. */
void noctui_draw_vline(noctuiCtx *ctx, int x, int y, int len,
                       NoctuiLineStyle style, NoctuiAttr attr);

/* Scroll a rectangular region of the back buffer up or down by
 * n rows.  Vacated rows are filled with the default cell.
 *
 * Operates entirely on the back buffer; no escape sequences are
 * emitted until noctui_present(). */
void noctui_scroll_region(noctuiCtx *ctx, int x, int y,
                          int w, int h,
                          int n, NoctuiScrollDir direction);

/* ── Attribute constructors ───────────────────────────────── */

/* Build a NoctuiAttr with 24-bit foreground and background colours.
 *
 * Falls back to ANSI-256 nearest-colour approximation if the
 * terminal does not support true colour.
 *
 * text_attrs is a bitmask of NOCTUI_ATTR_* flags. */
NoctuiAttr noctui_attr_rgb(const noctuiCtx *ctx,
                            uint8_t fr, uint8_t fg, uint8_t fb,
                            uint8_t br, uint8_t bg, uint8_t bb,
                            uint8_t text_attrs);

/* Build a NoctuiAttr with ANSI-256 palette indices for foreground
 * and background.  Indices 0–255 are valid. */
NoctuiAttr noctui_attr_256(uint8_t fg_idx, uint8_t bg_idx,
                            uint8_t text_attrs);

/* Build a NoctuiAttr that uses the terminal's default foreground
 * and background colours (useful for resetting to terminal theme). */
NoctuiAttr noctui_attr_default(uint8_t text_attrs);

/* ── Input ────────────────────────────────────────────────── */

/* Non-blocking event read.
 *
 * Dequeues the next event from the input ring buffer into *ev.
 * Return 1 if an event was available, 0 if the queue is empty.
 * Never blocks.
 *
 * Thread safety: safe to call from the render thread while the
 * input thread is running (lock-free ring buffer). */
int noctui_poll_event(noctuiCtx *ctx, NoctuiEvent *ev);

/* Blocking event read with optional timeout.
 *
 * Blocks until an event is available or timeout_ms ms have elapsed.
 * Pass -1 for an indefinite wait (saves CPU when the TUI is idle).
 *
 * Return 1 if an event was dequeued, 0 on timeout, -1 on error.
 *
 * This function starts the input thread on first call. */
int noctui_wait_event(noctuiCtx *ctx, NoctuiEvent *ev,
                      int timeout_ms);

/* Enable mouse tracking.
 *
 * mode is a bitmask of NOCTUI_MOUSE_* flags.  Uses the SGR (1006)
 * mouse protocol if the terminal supports it; falls back to X10. */
void noctui_enable_mouse(noctuiCtx *ctx, uint8_t mode);
void noctui_disable_mouse(noctuiCtx *ctx);

/* Enable / disable focus in/out events (NOCTUI_EV_FOCUS_IN / OUT).
 * Not all terminals support this. */
void noctui_enable_focus_events(noctuiCtx *ctx);
void noctui_disable_focus_events(noctuiCtx *ctx);

/* Enable / disable bracketed paste mode.  Pasted text is wrapped in
 * PASTE_START / PASTE_END events rather than individual keystrokes. */
void noctui_enable_bracketed_paste(noctuiCtx *ctx);
void noctui_disable_bracketed_paste(noctuiCtx *ctx);

/* ── Utilities ────────────────────────────────────────────── */

/* Return a human-readable string for a NoctuiError code.
 * The returned pointer points to a static string; do NOT free it. */
const char *noctui_strerror(int err);

/* Redirect library debug/warning output to fp.
 * Pass NULL to suppress all internal logging (default).
 * Thread safety: the file pointer is accessed under a spinlock;
 * safe to call from any thread. */
void noctui_set_log(noctuiCtx *ctx, FILE *fp);

/* Set the terminal window title via OSC 2 escape sequence.
 * str must be NUL-terminated.  Control characters are silently
 * stripped.  No-ops if the terminal does not support OSC. */
void noctui_set_title(noctuiCtx *ctx, const char *str);

/* Register a callback invoked after buffer reallocation following
 * a terminal resize.  The callback receives the new dimensions and
 * the user-data pointer. */
void noctui_set_resize_callback(noctuiCtx *ctx,
                                NoctuiResizeFn fn, void *user);

/* Set or clear a library flag.
 *
 * flag — one of NOCTUI_FLAG_*.
 * val  — non-zero to set, zero to clear.
 *
 * Flags must be set BEFORE calling noctui_init() to take effect. */
void noctui_set_flag(noctuiCtx *ctx, uint32_t flag, int val);

#ifdef __cplusplus
}
#endif

#endif
