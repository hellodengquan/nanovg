# Integration tests for NanoVG scissor clipping.
#
# Builds the library source with a recording mock backend (no GL required) and
# runs the scissor integration test binary.
#
#   make -C tests        # build and run
#   make -C tests clean  # remove the build directory

CC ?= cc
CFLAGS ?= -std=c99 -O2 -Wall -Wextra
CPPFLAGS += -I../src
LDLIBS += -lm

BUILD := build
TARGET := $(BUILD)/nanovg_scissor_test

SRC := ../src/nanovg.c
HDR := ../src/nanovg.h

all: run

$(TARGET): $(SRC) $(HDR) nanovg_scissor_test.c
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $(SRC) nanovg_scissor_test.c $(LDLIBS)

run: $(TARGET)
	./$(TARGET)

clean:
	rm -rf $(BUILD)

.PHONY: all run clean
