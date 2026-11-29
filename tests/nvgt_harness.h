/*
 * Shared helpers for the NanoVG integration tests.
 *
 * Everything here is about turning a real NanoVG frame (rendered through the
 * OpenGL 3 backend into an off-screen framebuffer) into a float RGBA buffer the
 * assertions can inspect.
 */
#ifndef NVGT_HARNESS_H
#define NVGT_HARNESS_H

#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <math.h>

#include "nanovg.h"
#include "nvgt_gl.h"

/* nanovg_gl.h only declares the backend entry points when the corresponding
 * NANOVG_GLx macro is visible; the implementation itself is compiled once in
 * nvgt_backend.c. */
#ifndef NANOVG_GL3
#  define NANOVG_GL3 1
#endif
#include "nanovg_gl.h"

typedef struct NVGTTest {
	const char* name;
	int checks;
	int checks_failed;
	int failures;
	int max_report;
} NVGTTest;

/* A rendered RGBA8 frame, converted to floats in [0,1].  Row 0 is y == 0 in
 * NanoVG coordinates. */
typedef struct NVGTImage {
	int w;
	int h;
	float* px; /* RGBA, w*h*4 floats */
} NVGTImage;

static void nvgt_fail(NVGTTest* t, const char* file, int line, const char* fmt, ...)
{
	va_list ap;
	t->checks_failed++;
	t->failures++;
	if (t->failures <= t->max_report) {
		fprintf(stderr, "FAIL %s (%s:%d): ", t->name, file, line);
		va_start(ap, fmt);
		vfprintf(stderr, fmt, ap);
		va_end(ap);
		fprintf(stderr, "\n");
	}
}

#define NVGT_CHECK(cond) \
	do { \
		t->checks++; \
		if (!(cond)) nvgt_fail(t, __FILE__, __LINE__, "check failed: %s", #cond); \
	} while (0)

static void* nvgt_alloc(size_t n)
{
	void* p = malloc(n > 0 ? n : 1);
	if (p == NULL) {
		fprintf(stderr, "out of memory\n");
		exit(2);
	}
	return p;
}

/* Creates the off-screen target and a NanoVG context.  Returns NULL on failure */
static NVGcontext* nvgt_create(int width, int height)
{
	NVGcontext* vg;

	if (!nvgt_gl_create_offscreen(width, height))
		return NULL;

	vg = nvgCreateGL3(NVG_ANTIALIAS | NVG_STENCIL_STROKES);
	if (vg == NULL) {
		fprintf(stderr, "could not create NanoVG GL3 context\n");
		nvgt_gl_destroy_offscreen();
		return NULL;
	}
	return vg;
}

static void nvgt_destroy(NVGcontext* vg)
{
	if (vg != NULL)
		nvgDeleteGL3(vg);
	nvgt_gl_destroy_offscreen();
}

/* Begins a frame on the off-screen target.  The target is cleared to fully
 * transparent black; NanoVG renders as if onto a transparent stage. */
static void nvgt_begin(NVGcontext* vg, int width, int height)
{
	nvgt_gl_bind_framebuffer();
	nvgt_gl_clear();
	nvgBeginFrame(vg, (float)width, (float)height, 1.0f);
}

/* Ends the frame, then reads the target back into a float image. */
static void nvgt_end(NVGcontext* vg, NVGTImage* out)
{
	int w = nvgt_gl_width();
	int h = nvgt_gl_height();
	unsigned char* rgba;
	int i, n;

	nvgEndFrame(vg);
	glFinish();

	rgba = (unsigned char*)nvgt_alloc((size_t)w * (size_t)h * 4u);
	if (!nvgt_gl_read_rgba(rgba)) {
		fprintf(stderr, "could not read back the off-screen framebuffer\n");
		exit(2);
	}

	out->w = w;
	out->h = h;
	out->px = (float*)nvgt_alloc(sizeof(float) * (size_t)w * (size_t)h * 4u);
	n = w * h * 4;
	for (i = 0; i < n; i++)
		out->px[i] = (float)rgba[i] / 255.0f;

	free(rgba);
}

static void nvgt_image_free(NVGTImage* img)
{
	free(img->px);
	img->px = NULL;
	img->w = img->h = 0;
}

/* Pixel accessor; out-of-range reads return 0 (transparent black). */
static const float* nvgt_px(const NVGTImage* img, int x, int y)
{
	static const float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	if (x < 0 || y < 0 || x >= img->w || y >= img->h)
		return zero;
	return &img->px[((size_t)y * (size_t)img->w + (size_t)x) * 4u];
}

static void nvgt_color_at(const NVGTImage* img, int x, int y, float out[4])
{
	const float* p = nvgt_px(img, x, y);
	out[0] = p[0];
	out[1] = p[1];
	out[2] = p[2];
	out[3] = p[3];
}

/* Renders one frame with a user supplied drawing callback.  The callback runs
 * between nvgBeginFrame() and nvgEndFrame(). */
typedef void (*NVGTDrawFn)(NVGcontext* vg, void* user);

static void nvgt_render(NVGcontext* vg, NVGTDrawFn draw, void* user, NVGTImage* out)
{
	int w = nvgt_gl_width();
	int h = nvgt_gl_height();
	nvgt_begin(vg, w, h);
	draw(vg, user);
	nvgt_end(vg, out);
}

#endif /* NVGT_HARNESS_H */
