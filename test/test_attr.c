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
#define MICRO_TESTS_IMPLEMENTATION
#include "../micro-tests.h"

#include "../noctui.h"

TEST(attr, default_creates_no_text_attrs)
{
    NoctuiAttr a = noctui_attr_default(0);
    ASSERT_EQ((int)(a & 0xFF), 0);
    ASSERT_EQ((int)((a >> 8) & 0xFF),
              (int)((NOCTUI_CM_DEFAULT_FG
                     | NOCTUI_CM_DEFAULT_BG) >> 8));
    TEST_SUCCESS;
}

TEST(attr, default_with_bold)
{
    NoctuiAttr a = noctui_attr_default(NOCTUI_ATTR_BOLD);
    ASSERT_EQ((int)(a & 0xFF), NOCTUI_ATTR_BOLD);
    TEST_SUCCESS;
}

TEST(attr, attr_256_stores_indices)
{
    NoctuiAttr a = noctui_attr_256(42, 13, NOCTUI_ATTR_UNDERLINE);
    int fg = (int)((a >> 40) & 0xFF);
    int bg = (int)((a >> 16) & 0xFF);
    ASSERT_EQ(fg, 42);
    ASSERT_EQ(bg, 13);
    TEST_SUCCESS;
}

TEST(attr, strerror_returns_non_null)
{
    const char *s = noctui_strerror(NOCTUI_OK);
    ASSERT(s != NULL);
    TEST_SUCCESS;
}

TEST(attr, strerror_unknown)
{
    const char *s = noctui_strerror(-999);
    ASSERT(s != NULL);
    TEST_SUCCESS;
}

MICRO_TESTS_MAIN
