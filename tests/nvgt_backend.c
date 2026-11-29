/*
 * NanoVG OpenGL 3 backend, compiled exactly once for the integration tests.
 *
 * nanovg_gl.h is a header-only backend: the implementation must live in one
 * translation unit.  Keeping it here lets several test files share the same
 * process-wide GL state without recompiling the backend per file.
 */

#include "nvgt_gl.h" /* GL headers first */

#include "nanovg.h"
#define NANOVG_GL3_IMPLEMENTATION
#include "nanovg_gl.h"
