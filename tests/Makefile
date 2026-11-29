# Headless unit tests for nanovg curve flattening.
# No GPU backend is required: the test includes nanovg.c directly and drives
# the internal tessellation with stub renderer callbacks.

CC ?= cc
CFLAGS ?= -std=c99 -Wall -Wextra -Wno-unused-parameter -g -O0 -I../src
LDFLAGS ?= -lm

BIN := tess_test
SRC := tess_test.c

.PHONY: all test clean

all: $(BIN)

$(BIN): $(SRC) ../src/nanovg.c
	$(CC) $(CFLAGS) -o $@ $(SRC) $(LDFLAGS)

test: $(BIN)
	./$(BIN)

clean:
	rm -f $(BIN) *.o
	rm -rf $(BIN).dSYM
