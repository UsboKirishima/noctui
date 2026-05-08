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
#include "xmalloc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Allocate n bytes of heap memory.  Aborts the process with a
 * diagnostic message to stderr if the allocation fails.
 *
 * Parameters:
 *   n: Number of bytes to allocate.
 * Returns: Pointer to the allocated memory (never NULL).
 * Thread Safety: Safe to call from any thread.  Abort-on-fail is
 *   inherently not thread-safe in the sense that one thread's OOM
 *   kills the entire process, which is the intended behaviour.
 * Example:
 *   int *arr = xmalloc(10 * sizeof(int));
 */
void *xmalloc(size_t n)
{
    void *p = malloc(n);
    if (!p) {
        fprintf(stderr, "xmalloc: out of memory (%zu bytes)\n", n);
        abort();
    }
    return p;
}

/* Allocate zero-initialised heap memory for an array of n elements
 * each s bytes in size.  Aborts on allocation failure.
 *
 * Parameters:
 *   n: Number of elements.
 *   s: Size of each element in bytes.
 * Returns: Pointer to the zero-initialised memory (never NULL).
 * Thread Safety: Same as xmalloc().
 * Example:
 *   int *arr = xcalloc(10, sizeof(int));
 */
void *xcalloc(size_t n, size_t s)
{
    void *p = calloc(n, s);
    if (!p) {
        fprintf(stderr, "xcalloc: out of memory"
                " (%zu x %zu bytes)\n", n, s);
        abort();
    }
    return p;
}

/* Resize a previously allocated heap block to n bytes.
 * If p is NULL, behaves like xmalloc(n).
 * Aborts on allocation failure.
 *
 * Parameters:
 *   p: Previously allocated pointer (or NULL).
 *   n: New size in bytes.
 * Returns: Pointer to the resized memory (never NULL).
 * Thread Safety: Same as xmalloc().
 * Example:
 *   arr = xrealloc(arr, 20 * sizeof(int));
 */
void *xrealloc(void *p, size_t n)
{
    void *q = realloc(p, n);
    if (!q) {
        fprintf(stderr, "xrealloc: out of memory (%zu bytes)\n", n);
        abort();
    }
    return q;
}

/* Free the memory pointed to by *p and set *p to NULL.
 * Accepts a pointer-to-pointer so the caller's variable is
 * automatically cleared, preventing use-after-free.
 * If p is NULL or *p is NULL, this is a no-op.
 *
 * Parameters:
 *   p: Pointer to a pointer that will be freed and set to NULL.
 * Thread Safety: Safe to call from any thread as long as no other
 *   thread is concurrently reading or writing *p.
 * Example:
 *   int *arr = xmalloc(10 * sizeof(int));
 *   xfree_(&arr);  // arr is now NULL
 */
void xfree_(void **p)
{
    if (p && *p) {
        free(*p);
        *p = NULL;
    }
}
