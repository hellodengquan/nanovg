# Integration tests for NanoVG rendering.
#
#   make -C tests          # build and run
#   make -C tests build    # build only
#
# The tests render through the OpenGL 3 backend into an off-screen framebuffer,
# so no window or display server is required on macOS.  On other platforms see
# nvgt_gl.c for how to supply a headless context.

CC      ?= cc
CFLAGS  ?= -O1 -g
WARN     = -Wall -Wextra -Wno-unused-parameter
INCLUDES = -I../src -I.

BUILD    = build
TARGET   = $(BUILD)/nanovg_paint_lights_test

COMMON_SRC = ../src/nanovg.c nvgt_backend.c nvgt_gl.c
TEST_SRC   = nanovg_paint_lights_test.c

ifeq ($(shell uname -s),Darwin)
LDLIBS = -framework OpenGL
else
LDLIBS = -lGL -lm
endif

all: run

$(TARGET): $(COMMON_SRC) $(TEST_SRC) nvgt_gl.h nvgt_harness.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(WARN) $(INCLUDES) $(COMMON_SRC) $(TEST_SRC) -o $@ $(LDLIBS) -lm

build: $(TARGET)

run: $(TARGET)
	./$(TARGET)

clean:
	rm -rf $(BUILD)

.PHONY: all build run clean
