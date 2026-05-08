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
#include "../xmalloc.h"
#include "../platform.h"

#include <string.h>
#include <termios.h>
#include <unistd.h>

static struct {
    int mock_cols;
    int mock_rows;
    int mock_caps;
    int stdin_available;
} mock;

/* Initialise the mock platform with fixed dimensions and caps. */
void mock_platform_init(int cols, int rows, int caps)
{
    mock.mock_cols = cols;
    mock.mock_rows = rows;
    mock.mock_caps = caps;
    mock.stdin_available = 0;
}

int noctui__enter_raw_mode(struct termios *saved)
{
    (void)saved;
    return 0;
}

void noctui__exit_raw_mode(struct termios *saved)
{
    (void)saved;
}

int noctui__get_term_size(int *cols, int *rows)
{
    *cols = mock.mock_cols;
    *rows = mock.mock_rows;
    return 0;
}

int noctui__detect_caps(void)
{
    return mock.mock_caps;
}

int noctui__poll_stdin(int timeout_ms)
{
    (void)timeout_ms;
    return mock.stdin_available;
}
