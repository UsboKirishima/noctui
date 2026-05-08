# Copyright (c) 2026-Present, Davide Usberti <usbertibox@gmail.com>
# All rights reserved.
#
# Redistribution and use in source and binary forms, with or without
# modification, are permitted provided that the following conditions are met:
#
# 1. Redistributions of source code must retain the above copyright notice, this
# list of conditions and the following disclaimer.
#
# 2. Redistributions in binary form must reproduce the above copyright notice,
# this list of conditions and the following disclaimer in the documentation
# and/or other materials provided with the distribution.
#
# 3. Neither the name of the copyright holder nor the names of its
# contributors may be used to endorse or promote products derived from
# this software without specific prior written permission.
#
# THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
# AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
# IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
# DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
# FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
# DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
# SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
# CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
# OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
# OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
CC       ?= gcc
CFLAGS   ?= -std=c11 -Wall -Wextra -Wpedantic -Werror -O2
AR       ?= ar
ARFLAGS  ?= rcs

PREFIX   ?= /usr/local

SRCS      = noctui.c xmalloc.c platform.c
OBJS      = $(SRCS:.c=.o)

LIB_STATIC = libnoctui.a
LIB_SHARED = libnoctui.so

TEST_SRCS  = test/test_attr.c test/test_cell.c
TEST_BINS  = $(TEST_SRCS:.c=)
TEST_LD    = micro-tests.ld

EXAMPLE_SRCS = examples/hello.c examples/form.c examples/colour_picker.c
EXAMPLE_BINS = $(EXAMPLE_SRCS:.c=)

.PHONY: all clean test benchmark memcheck asan format amalgamate docs install

all: $(LIB_STATIC) $(LIB_SHARED)

%.o: %.c noctui.h xmalloc.h platform.h
	$(CC) $(CFLAGS) -fPIC -c -o $@ $<

$(LIB_STATIC): $(OBJS)
	$(AR) $(ARFLAGS) $@ $^

$(LIB_SHARED): $(OBJS)
	$(CC) $(CFLAGS) -shared -o $@ $^

test: $(TEST_BINS)
	@for t in $(TEST_BINS); do \
		echo "Running $$t..." ; \
		./$$t --quiet ; \
	done
	@echo "All tests passed."

test/test_attr: test/test_attr.c $(LIB_STATIC) $(TEST_LD)
	$(CC) $(CFLAGS) -o $@ $< $(LIB_STATIC) -lpthread -Wl,-T,$(TEST_LD)

test/test_cell: test/test_cell.c $(LIB_STATIC) $(TEST_LD)
	$(CC) $(CFLAGS) -o $@ $< $(LIB_STATIC) -lpthread -Wl,-T,$(TEST_LD)

examples/hello: examples/hello.c $(LIB_STATIC)
	$(CC) $(CFLAGS) -o $@ $< $(LIB_STATIC) -lpthread

examples/form: examples/form.c $(LIB_STATIC)
	$(CC) $(CFLAGS) -o $@ $< $(LIB_STATIC) -lpthread

examples/colour_picker: examples/colour_picker.c $(LIB_STATIC)
	$(CC) $(CFLAGS) -o $@ $< $(LIB_STATIC) -lpthread

benchmark: benchmark.c $(LIB_STATIC)
	$(CC) $(CFLAGS) -o $@ $< $(LIB_STATIC) -lpthread

memcheck: test
	valgrind --leak-check=full --error-exitcode=1 \
		./test/test_attr --quiet 2>&1 | grep -v '^\-\-'

asan: CFLAGS += -fsanitize=address,undefined -g -O1
asan: clean all test

format:
	clang-format -i -style=file *.c *.h test/*.c examples/*.c 2>/dev/null || true

amalgamate:
	@echo "Amalgamation not yet implemented. See specification §14(d)."

docs:
	@echo "Generating docs is not yet automated."

clean:
	rm -f $(OBJS) $(LIB_STATIC) $(LIB_SHARED)
	rm -f $(TEST_BINS) test/*.o
	rm -f $(EXAMPLE_BINS) examples/*.o
	rm -f benchmark benchmark.o

install: $(LIB_STATIC) $(LIB_SHARED) noctui.h
	install -d $(DESTDIR)$(PREFIX)/lib
	install -d $(DESTDIR)$(PREFIX)/include/noctui
	install -m 644 $(LIB_STATIC) $(DESTDIR)$(PREFIX)/lib/
	install -m 755 $(LIB_SHARED) $(DESTDIR)$(PREFIX)/lib/
	install -m 644 noctui.h $(DESTDIR)$(PREFIX)/include/noctui/
