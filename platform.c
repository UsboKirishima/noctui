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
#define _POSIX_C_SOURCE 199309L
#include "platform.h"
#include "noctui.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

/* Save the current terminal attributes, then switch stdin to raw
 * mode by disabling canonical processing, echo, and signal-generating
 * characters (^C, ^\, ^Z).  The saved termios must be passed to
 * noctui__exit_raw_mode() to restore the terminal on shutdown.
 *
 * Raw-mode settings applied:
 *   - ICRNL, IXON, BRKINT, INPCK, ISTRIP cleared (input)
 *   - OPOST cleared (output: no NL→CRNL translation)
 *   - CS8 set (character size)
 *   - ECHO, ICANON, IEXTEN, ISIG cleared (line discipline)
 *   - VMIN = 0, VTIME = 1 (non-blocking reads with 100 ms timeout)
 *
 * Parameters:
 *   saved: Out-parameter; the current termios are written here so
 *          the caller can restore them later.
 * Returns: 0 on success, -1 on error (errno is set by tcgetattr or
 *          tcsetattr).
 * Thread Safety: Not safe to call concurrently on the same terminal.
 * Example:
 *   struct termios saved;
 *   if (noctui__enter_raw_mode(&saved) < 0) { error... }
 */
int noctui__enter_raw_mode(struct termios *saved)
{
    struct termios raw;
    if (tcgetattr(STDIN_FILENO, saved) < 0)
        return -1;
    raw = *saved;
    raw.c_iflag &= ~(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
    raw.c_oflag &= ~(OPOST);
    raw.c_cflag |= (CS8);
    raw.c_lflag &= ~(ECHO | ICANON | IEXTEN | ISIG);
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 1;
    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) < 0)
        return -1;
    return 0;
}

/* Restore terminal attributes previously saved by
 * noctui__enter_raw_mode().  Should be called during normal shutdown
 * (the SIGINT/SIGTERM handlers also call this).
 *
 * Parameters:
 *   saved: The termios struct filled in by enter_raw_mode().
 * Thread Safety: Not safe to call concurrently on the same terminal.
 * Example:
 *   noctui__exit_raw_mode(&saved);
 */
void noctui__exit_raw_mode(struct termios *saved)
{
    tcsetattr(STDIN_FILENO, TCSAFLUSH, saved);
}

/* Query the terminal emulator for the current window size in
 * character cells via the TIOCGWINSZ ioctl.
 *
 * Parameters:
 *   cols: Out-parameter; receives the number of columns.
 *   rows: Out-parameter; receives the number of rows.
 * Returns: 0 on success, -1 on error (errno set by ioctl).
 * Thread Safety: Safe; operates on a file descriptor.
 * Example:
 *   int c, r;
 *   if (noctui__get_term_size(&c, &r) == 0)
 *       printf("Terminal is %dx%d\n", c, r);
 */
int noctui__get_term_size(int *cols, int *rows)
{
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) < 0)
        return -1;
    *cols = (int)ws.ws_col;
    *rows = (int)ws.ws_row;
    return 0;
}

/* Probe the environment to determine terminal colour capabilities.
 * Inspects COLORTERM, VTE_VERSION, TERM_PROGRAM, and TERM environment
 * variables.
 *
 * The detection follows this logic:
 *   1. If COLORTERM contains "truecolor" or "24bit", set TRUECOLOR.
 *   2. If VTE_VERSION >= 3600, set TRUECOLOR.
 *   3. If TERM_PROGRAM is "iTerm.app" or "WezTerm", set TRUECOLOR.
 *   4. If TERM contains "256color", set 256COLOR.
 *   5. TRUECOLOR implies 256COLOR.
 *
 * Returns: Bitmask of NOCTUI_CAP_* values (may be 0).
 * Thread Safety: Safe; reads only environment variables.
 * Example:
 *   int caps = noctui__detect_caps();
 *   if (caps & NOCTUI_CAP_TRUECOLOR) { ... }
 */
int noctui__detect_caps(void)
{
    int caps = 0;
    const char *ct = getenv("COLORTERM");
    if (ct) {
        if (strstr(ct, "truecolor") || strstr(ct, "24bit"))
            caps |= NOCTUI_CAP_TRUECOLOR;
    }
    const char *vte = getenv("VTE_VERSION");
    if (vte) {
        long ver = atol(vte);
        if (ver >= 3600)
            caps |= NOCTUI_CAP_TRUECOLOR;
    }
    const char *tp = getenv("TERM_PROGRAM");
    if (tp) {
        if (strcmp(tp, "iTerm.app") == 0
            || strcmp(tp, "WezTerm") == 0)
            caps |= NOCTUI_CAP_TRUECOLOR;
    }
    const char *term = getenv("TERM");
    if (term && strstr(term, "256color"))
        caps |= NOCTUI_CAP_256COLOR;
    if (caps & NOCTUI_CAP_TRUECOLOR)
        caps |= NOCTUI_CAP_256COLOR;
    return caps;
}

/* Poll stdin for incoming data, waiting at most timeout_ms
 * milliseconds.  Uses poll(2) internally.
 *
 * Parameters:
 *   timeout_ms: Maximum time to wait in milliseconds.
 *               Negative values are not treated specially (pass
 *               through to poll()).
 * Returns: 1 if data is available to read,
 *          0 if the timeout expired,
 *         -1 on error (errno set).
 * Thread Safety: Safe.  Multiple threads should not poll the same fd
 *   concurrently.
 * Example:
 *   int rc = noctui__poll_stdin(50);
 *   if (rc > 0) { read(STDIN_FILENO, &ch, 1); }
 */
int noctui__poll_stdin(int timeout_ms)
{
    struct pollfd pfd;
    pfd.fd = STDIN_FILENO;
    pfd.events = POLLIN;
    int ret = poll(&pfd, 1, timeout_ms);
    if (ret < 0 && errno == EINTR)
        return 0;
    return ret > 0 ? 1 : 0;
}
