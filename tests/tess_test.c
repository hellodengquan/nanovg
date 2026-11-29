/*
 * tess_test.c — Unit tests for the contour accuracy of Bezier curve flattening.
 *
 * Context
 * -------
 * When a vector glyph (e.g. an enlarged word mark) is rendered, every quadratic
 * Bezier stroke is raised to a cubic by nvgQuadTo() and then recursively
 * subdivided by nvg__tesselateBezier() into a chain of straight edges.  The
 * tessellation tolerance is tessTol = 0.25 / devicePixelRatio, so the geometric
 * error is meant to stay constant measured in *screen pixels* regardless of
 * the canvas pixel density.
 *
 * What these tests assert (and, deliberately, what they do not)
 * -------------------------------------------------------------
 * The flattening is checked as a geometric approximation problem, not against a
 * reference implementation:
 *
 *   1. The output polyline covers both curve ends, every polyline vertex lies
 *      on the true analytic curve, and adjacent vertices are distinct.  Either
 *      winding is accepted because the flatten step enforces its own winding
 *      convention and may reverse the path.
 *   2. The one-sided Hausdorff distance from the true curve (sampled densely)
 *      to the output polyline stays under a screen-pixel bound.  This measures
 *      how far the straight-edge contour can bulge away from the real curve.
 *
 * The tests never pin down the number, exact positions, or parameter order of
 * segments.  Any subdivision strategy that meets the pixel error budget is
 * accepted, so a different (finer or coarser but still valid) flattening
 * implementation keeps passing.
 *
 * Both a short, sharply turning stroke and a very long, shallow stroke are
 * exercised, and every case is re-run at several device pixel ratios.  The same
 * screen-pixel error limit applies at every ratio, while the device-space error
 * must shrink as the ratio grows (i.e. more segments are produced on a
 * high-density canvas).
 *
 * The file includes nanovg.c directly so it can drive the internal flattening
 * path and read back the cached polygon without a GPU backend; the renderer
 * callbacks below are empty stubs.
 */

/* Include the implementation directly so the test can call the internal
 * flattening path and read the cached polygon without a GPU backend; the
 * renderer callbacks below are empty stubs. */
#include "../src/nanovg.c"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Minimal test harness                                                */
/* ------------------------------------------------------------------ */

static int g_tests_run;
static int g_tests_failed;
static int g_checks_failed;

#define CHECK(cond)                                                          \
	do {                                                                   \
		if (!(cond)) {                                                     \
			++g_checks_failed;                                             \
			printf("    FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
		}                                                                  \
	} while (0)

#define RUN_TEST(call)                                                       \
	do {                                                                   \
		int failed_before = g_checks_failed;                              \
		++g_tests_run;                                                     \
		printf("- %s\n", #call);                                          \
		(call);                                                           \
		if (g_checks_failed != failed_before) ++g_tests_failed;           \
	} while (0)

/* Error budget in screen pixels.  The library targets a quarter-pixel
 * tessellation tolerance; half a pixel leaves headroom for floating point
 * rounding and the discrete sampling used below while still failing any
 * visibly faceted flattening. */
#define SCREEN_ERROR_LIMIT_PX 0.5f

/* Number of analytic samples taken along each curve when measuring the
 * distance to the output polyline.  Dense enough that the measured maximum is
 * a close estimate of the true one-sided Hausdorff distance. */
#define CURVE_SAMPLES 512

typedef struct {
	float p0[2]; /* start point        */
	float c[2];  /* quadratic control  */
	float p1[2]; /* end point          */
} QuadCurve;

typedef struct {
	float p0[2]; /* start point          */
	float c0[2]; /* first cubic control  */
	float c1[2]; /* second cubic control */
	float p1[2]; /* end point            */
} CubicCurve;

/* ------------------------------------------------------------------ */
/* Stub renderer: enough of NVGparams to create a headless context     */
/* ------------------------------------------------------------------ */

static int stub_render_create(void* uptr)
{
	(void)uptr;
	return 1;
}

static int stub_render_create_texture(void* uptr, int type, int w, int h,
                                       int imageFlags, const unsigned char* data)
{
	(void)uptr; (void)type; (void)w; (void)h; (void)imageFlags; (void)data;
	/* Non-zero handle: nvgCreateInternal treats 0 as failure. */
	return 1;
}

static int stub_render_delete_texture(void* uptr, int image)
{
	(void)uptr; (void)image;
	return 1;
}

static int stub_render_update_texture(void* uptr, int image, int x, int y,
                                      int w, int h, const unsigned char* data)
{
	(void)uptr; (void)image; (void)x; (void)y; (void)w; (void)h; (void)data;
	return 1;
}

static int stub_render_get_texture_size(void* uptr, int image, int* w, int* h)
{
	(void)uptr; (void)image;
	if (w) *w = 0;
	if (h) *h = 0;
	return 1;
}

static void stub_render_viewport(void* uptr, float width, float height,
                                 float devicePixelRatio)
{
	(void)uptr; (void)width; (void)height; (void)devicePixelRatio;
}

static void stub_render_cancel(void* uptr)
{
	(void)uptr;
}

static void stub_render_flush(void* uptr)
{
	(void)uptr;
}

static void stub_render_fill(void* uptr, NVGpaint* paint,
                             NVGcompositeOperationState op, NVGscissor* scissor,
                             float fringe, const float* bounds,
                             const NVGpath* paths, int npaths)
{
	(void)uptr; (void)paint; (void)op; (void)scissor; (void)fringe;
	(void)bounds; (void)paths; (void)npaths;
}

static void stub_render_stroke(void* uptr, NVGpaint* paint,
                               NVGcompositeOperationState op, NVGscissor* scissor,
                               float fringe, float strokeWidth,
                               const NVGpath* paths, int npaths)
{
	(void)uptr; (void)paint; (void)op; (void)scissor; (void)fringe;
	(void)strokeWidth; (void)paths; (void)npaths;
}

static void stub_render_triangles(void* uptr, NVGpaint* paint,
                                  NVGcompositeOperationState op,
                                  NVGscissor* scissor, const NVGvertex* verts,
                                  int nverts, float fringe)
{
	(void)uptr; (void)paint; (void)op; (void)scissor; (void)verts;
	(void)nverts; (void)fringe;
}

static void stub_render_delete(void* uptr)
{
	(void)uptr;
}

static NVGcontext* make_headless_context(void)
{
	NVGparams params;
	memset(&params, 0, sizeof(params));
	params.userPtr = NULL;
	params.edgeAntiAlias = 1;
	params.renderCreate = stub_render_create;
	params.renderCreateTexture = stub_render_create_texture;
	params.renderDeleteTexture = stub_render_delete_texture;
	params.renderUpdateTexture = stub_render_update_texture;
	params.renderGetTextureSize = stub_render_get_texture_size;
	params.renderViewport = stub_render_viewport;
	params.renderCancel = stub_render_cancel;
	params.renderFlush = stub_render_flush;
	params.renderFill = stub_render_fill;
	params.renderStroke = stub_render_stroke;
	params.renderTriangles = stub_render_triangles;
	params.renderDelete = stub_render_delete;
	return nvgCreateInternal(&params);
}

/* ------------------------------------------------------------------ */
/* Analytic curve math (ground truth, independent of nanovg)           */
/* ------------------------------------------------------------------ */

static void quad_point(const QuadCurve* q, float t, float out[2])
{
	float u = 1.0f - t;
	float a = u * u;
	float b = 2.0f * u * t;
	float c = t * t;
	out[0] = a * q->p0[0] + b * q->c[0] + c * q->p1[0];
	out[1] = a * q->p0[1] + b * q->c[1] + c * q->p1[1];
}

static void cubic_point(const CubicCurve* c, float t, float out[2])
{
	float u = 1.0f - t;
	float a = u * u * u;
	float b = 3.0f * u * u * t;
	float d = 3.0f * u * t * t;
	float e = t * t * t;
	out[0] = a * c->p0[0] + b * c->c0[0] + d * c->c1[0] + e * c->p1[0];
	out[1] = a * c->p0[1] + b * c->c0[1] + d * c->c1[1] + e * c->p1[1];
}

/* Squared distance from point (x,y) to segment [a,b]. */
static float dist_to_segment_sq(float x, float y,
                                const float a[2], const float b[2])
{
	float vx = b[0] - a[0];
	float vy = b[1] - a[1];
	float wx = x - a[0];
	float wy = y - a[1];
	float len2 = vx * vx + vy * vy;
	float t, px, py, dx, dy;

	if (len2 <= 1e-20f) {
		dx = x - a[0];
		dy = y - a[1];
		return dx * dx + dy * dy;
	}

	t = (wx * vx + wy * vy) / len2;
	if (t < 0.0f) t = 0.0f;
	else if (t > 1.0f) t = 1.0f;

	px = a[0] + t * vx;
	py = a[1] + t * vy;
	dx = x - px;
	dy = y - py;
	return dx * dx + dy * dy;
}

/* One-sided Hausdorff estimate: max distance from dense curve samples to the
 * polyline, in whatever coordinate unit the inputs use. */
static float curve_to_polyline_error(int sample_count,
                                     void (*sample)(void* curve, float t, float out[2]),
                                     void* curve,
                                     const float* poly, int nverts)
{
	float worst = 0.0f;
	int i, j;

	for (i = 0; i <= sample_count; ++i) {
		float t = (float)i / (float)sample_count;
		float pt[2];
		float best = 1e30f;

		sample(curve, t, pt);

		for (j = 0; j < nverts - 1; ++j) {
			float d2 = dist_to_segment_sq(pt[0], pt[1],
			                             &poly[j * 2], &poly[(j + 1) * 2]);
			if (d2 < best) best = d2;
		}
		if (best > worst) worst = best;
	}
	return sqrtf(worst);
}

/* Distance from a polyline vertex to the analytic curve (densely sampled). */
static float vertex_to_curve_error(const float v[2], int sample_count,
                                   void (*sample)(void* curve, float t, float out[2]),
                                   void* curve)
{
	float best = 1e30f;
	int i;
	for (i = 0; i <= sample_count; ++i) {
		float t = (float)i / (float)sample_count;
		float pt[2], dx, dy, d2;
		sample(curve, t, pt);
		dx = v[0] - pt[0];
		dy = v[1] - pt[1];
		d2 = dx * dx + dy * dy;
		if (d2 < best) best = d2;
	}
	return sqrtf(best);
}

static void quad_sample_wrap(void* curve, float t, float out[2])
{
	quad_point((const QuadCurve*)curve, t, out);
}

static void cubic_sample_wrap(void* curve, float t, float out[2])
{
	cubic_point((const CubicCurve*)curve, t, out);
}

/* ------------------------------------------------------------------ */
/* Driving nanovg: build a path, flatten it, read the polygon back     */
/* ------------------------------------------------------------------ */

/* Flatten a single quadratic path at the given device pixel ratio.
 * Coordinates passed in are screen-space units; nvgBeginFrame sets the ratio,
 * and the path geometry is scaled by `ratio` so that the rendered shape covers
 * the same screen size at every density (this is what a canvas backing store
 * does).  The returned points are device-space coordinates. */
static int flatten_quad(NVGcontext* ctx, const QuadCurve* q, float pixel_ratio,
                        float* out_xy, int max_verts)
{
	const NVGpath* path;
	const NVGpoint* pts;
	int i;

	nvgBeginFrame(ctx, 1000.0f, 1000.0f, pixel_ratio);
	nvgBeginPath(ctx);
	nvgMoveTo(ctx, q->p0[0] * pixel_ratio, q->p0[1] * pixel_ratio);
	nvgQuadTo(ctx, q->c[0] * pixel_ratio, q->c[1] * pixel_ratio,
	          q->p1[0] * pixel_ratio, q->p1[1] * pixel_ratio);
	nvgFill(ctx); /* triggers nvg__flattenPaths; stub render fill is unused */

	if (ctx->cache->npaths != 1) return -1;
	path = &ctx->cache->paths[0];
	pts = ctx->cache->points;
	if (path->count > max_verts) return -1;

	for (i = 0; i < path->count; ++i) {
		out_xy[i * 2 + 0] = pts[path->first + i].x;
		out_xy[i * 2 + 1] = pts[path->first + i].y;
	}
	return path->count;
}

static int flatten_cubic(NVGcontext* ctx, const CubicCurve* c, float pixel_ratio,
                         float* out_xy, int max_verts)
{
	const NVGpath* path;
	const NVGpoint* pts;
	int i;

	nvgBeginFrame(ctx, 1000.0f, 1000.0f, pixel_ratio);
	nvgBeginPath(ctx);
	nvgMoveTo(ctx, c->p0[0] * pixel_ratio, c->p0[1] * pixel_ratio);
	nvgBezierTo(ctx,
	            c->c0[0] * pixel_ratio, c->c0[1] * pixel_ratio,
	            c->c1[0] * pixel_ratio, c->c1[1] * pixel_ratio,
	            c->p1[0] * pixel_ratio, c->p1[1] * pixel_ratio);
	nvgFill(ctx);

	if (ctx->cache->npaths != 1) return -1;
	path = &ctx->cache->paths[0];
	pts = ctx->cache->points;
	if (path->count > max_verts) return -1;

	for (i = 0; i < path->count; ++i) {
		out_xy[i * 2 + 0] = pts[path->first + i].x;
		out_xy[i * 2 + 1] = pts[path->first + i].y;
	}
	return path->count;
}

/* Structural checks independent of the chosen subdivision scheme:
 *  - at least two vertices (a start and an end),
 *  - consecutive vertices are distinct in device space,
 *  - endpoints coincide with the analytic curve ends,
 *  - every polyline vertex lies on the analytic curve.
 *
 * nvg__flattenPaths() enforces a winding convention and may reverse the whole
 * polygon, so the output orientation is not specified.  The check therefore
 * detects the orientation first (which polygon end matches the curve start)
 * and accepts either one. */
static void check_polyline_structure(const char* name,
                                     const float* poly, int nverts,
                                     const float start[2], const float end[2],
                                     float coord_scale,
                                     void (*sample)(void*, float, float[2]),
                                     void* curve)
{
	float tol = 1e-3f * coord_scale; /* relative to the shape's size */
	int reversed = 0;
	int i;

	CHECK(nverts >= 2);
	if (nverts < 2) {
		printf("    [%s] polyline has %d vertices\n", name, nverts);
		return;
	}

	/* Orientation: pick whichever endpoint is closer to the curve start. */
	{
		float d_first = (poly[0] - start[0]) * (poly[0] - start[0])
		              + (poly[1] - start[1]) * (poly[1] - start[1]);
		float d_last = (poly[(nverts - 1) * 2] - start[0]) * (poly[(nverts - 1) * 2] - start[0])
		             + (poly[(nverts - 1) * 2 + 1] - start[1]) * (poly[(nverts - 1) * 2 + 1] - start[1]);
		reversed = (d_last < d_first);
	}

	for (i = 0; i < nverts - 1; ++i) {
		float dx = poly[(i + 1) * 2] - poly[i * 2];
		float dy = poly[(i + 1) * 2 + 1] - poly[i * 2 + 1];
		CHECK(dx * dx + dy * dy > 1e-12f);
	}

	/* Endpoint coincidence, accounting for either orientation. */
	if (!reversed) {
		CHECK(fabsf(poly[0] - start[0]) <= tol);
		CHECK(fabsf(poly[1] - start[1]) <= tol);
		CHECK(fabsf(poly[(nverts - 1) * 2] - end[0]) <= tol);
		CHECK(fabsf(poly[(nverts - 1) * 2 + 1] - end[1]) <= tol);
	} else {
		CHECK(fabsf(poly[(nverts - 1) * 2] - start[0]) <= tol);
		CHECK(fabsf(poly[(nverts - 1) * 2 + 1] - start[1]) <= tol);
		CHECK(fabsf(poly[0] - end[0]) <= tol);
		CHECK(fabsf(poly[1] - end[1]) <= tol);
	}

	for (i = 0; i < nverts; ++i) {
		const float* v = reversed ? &poly[(nverts - 1 - i) * 2] : &poly[i * 2];
		float d = vertex_to_curve_error(v, CURVE_SAMPLES, sample, curve);
		if (d > tol)
			printf("    [%s] vertex %d at (%.4f, %.4f) is %.5f off the curve\n",
			       name, i, v[0], v[1], d);
		CHECK(d <= tol);
	}
	/* Note: a parameter-monotonicity check is intentionally omitted.  Some
	 * valid glyph strokes loop back so the curve comes close to itself, and
	 * the nearest-parameter projection is not unique or not monotonic there.
	 * Endpoint coincidence, on-curve vertices and the Hausdorff bound fully
	 * characterize contour accuracy without it. */
}

/* ------------------------------------------------------------------ */
/* Test curves                                                         */
/* ------------------------------------------------------------------ */

/* Bounding-box diagonal of the three defining points, as a scale for
 * coordinate-space tolerances.  Uses the control point too, so a curve whose
 * handle sweeps far off the chord gets a sensible (looser) absolute tolerance. */
static float quad_shape_size(const QuadCurve* q)
{
	float minx = q->p0[0], maxx = q->p0[0];
	float miny = q->p0[1], maxy = q->p0[1];
	float xs[3], ys[3], dx, dy;
	int i;

	xs[0] = q->p0[0]; xs[1] = q->c[0]; xs[2] = q->p1[0];
	ys[0] = q->p0[1]; ys[1] = q->c[1]; ys[2] = q->p1[1];
	for (i = 1; i < 3; ++i) {
		if (xs[i] < minx) minx = xs[i];
		if (xs[i] > maxx) maxx = xs[i];
		if (ys[i] < miny) miny = ys[i];
		if (ys[i] > maxy) maxy = ys[i];
	}
	dx = maxx - minx;
	dy = maxy - miny;
	return sqrtf(dx * dx + dy * dy);
}

static float cubic_shape_size(const CubicCurve* c)
{
	float minx = c->p0[0], maxx = c->p0[0];
	float miny = c->p0[1], maxy = c->p0[1];
	float xs[4], ys[4], dx, dy;
	int i;

	xs[0] = c->p0[0]; xs[1] = c->c0[0]; xs[2] = c->c1[0]; xs[3] = c->p1[0];
	ys[0] = c->p0[1]; ys[1] = c->c0[1]; ys[2] = c->c1[1]; ys[3] = c->p1[1];
	for (i = 1; i < 4; ++i) {
		if (xs[i] < minx) minx = xs[i];
		if (xs[i] > maxx) maxx = xs[i];
		if (ys[i] < miny) miny = ys[i];
		if (ys[i] > maxy) maxy = ys[i];
	}
	dx = maxx - minx;
	dy = maxy - miny;
	return sqrtf(dx * dx + dy * dy);
}

/* A short stroke that turns sharply: control point far off the chord. */
static const QuadCurve kSharpTurnQuad = {
	{ 0.0f, 0.0f },
	{ 2.0f, 40.0f },
	{ 10.0f, 0.0f }
};

/* A long, very shallow stroke: the chord spans hundreds of units while the
 * control point barely lifts off it.  Flatness-based subdivision must still
 * resolve the gentle bow. */
static const QuadCurve kLongShallowQuad = {
	{ 0.0f, 100.0f },
	{ 500.0f, 106.0f },
	{ 1000.0f, 100.0f }
};

/* A diagonal tight turn, so correctness does not depend on axis alignment. */
static const QuadCurve kDiagonalQuad = {
	{ 50.0f, 50.0f },
	{ 60.0f, 5.0f },
	{ 95.0f, 95.0f }
};

/* A wide quadratic arc, typical of a rounded glyph bowl segment. */
static const QuadCurve kBowlQuad = {
	{ 0.0f, 0.0f },
	{ 100.0f, 200.0f },
	{ 200.0f, 0.0f }
};

/* Cubic counterpart of the tight turn (cubic path used directly by stroked
 * glyph outlines after quadratic->cubic raising). */
static const CubicCurve kHairpinCubic = {
	{ 0.0f, 0.0f },
	{ -30.0f, 60.0f },
	{ 40.0f, 60.0f },
	{ 10.0f, 0.0f }
};

/* Long shallow cubic. */
static const CubicCurve kLongShallowCubic = {
	{ 0.0f, 0.0f },
	{ 333.3333f, 8.0f },
	{ 666.6667f, 8.0f },
	{ 1000.0f, 0.0f }
};

static const float kPixelRatios[] = { 1.0f, 1.5f, 2.0f, 3.0f };
#define N_RATIOS (int)(sizeof(kPixelRatios) / sizeof(kPixelRatios[0]))

/* ------------------------------------------------------------------ */
/* Quadratic tests                                                     */
/* ------------------------------------------------------------------ */

static void run_quad_across_ratios(NVGcontext* ctx, const char* name,
                                   const QuadCurve* q)
{
	/* Device-space ground truth: scale the analytic curve the same way the
	 * path coordinates were scaled. */
	QuadCurve scaled;
	float poly[4096];
	float screen_errors[N_RATIOS];
	int seg_counts[N_RATIOS];
	int valid[N_RATIOS];
	float shape_size;
	int r, first_valid = -1;

	shape_size = quad_shape_size(q);
	if (shape_size < 1.0f) shape_size = 1.0f;

	for (r = 0; r < N_RATIOS; ++r) {
		float ratio = kPixelRatios[r];
		int nverts;

		nverts = flatten_quad(ctx, q, ratio, poly, (int)(sizeof(poly) / (2 * sizeof(float))));
		if (nverts < 2) {
			printf("    [%s] ratio %.1f: flattening produced %d vertices\n",
			       name, ratio, nverts);
			CHECK(nverts >= 2);
			valid[r] = 0;
			screen_errors[r] = 1e30f;
			seg_counts[r] = 0;
			continue;
		}
		valid[r] = 1;
		if (first_valid < 0) first_valid = r;
		seg_counts[r] = nverts - 1;

		scaled.p0[0] = q->p0[0] * ratio; scaled.p0[1] = q->p0[1] * ratio;
		scaled.c[0]  = q->c[0]  * ratio; scaled.c[1]  = q->c[1]  * ratio;
		scaled.p1[0] = q->p1[0] * ratio; scaled.p1[1] = q->p1[1] * ratio;

		check_polyline_structure(name, poly, nverts,
		                         scaled.p0, scaled.p1,
		                         shape_size * ratio,
		                         quad_sample_wrap, &scaled);

		/* Error measured in device pixels, then converted to screen pixels. */
		{
			float device_err = curve_to_polyline_error(
			    CURVE_SAMPLES, quad_sample_wrap, &scaled, poly, nverts);
			screen_errors[r] = device_err / ratio;

			printf("    [%s] ratio %.1f: %3d segments, max screen error %.4f px\n",
			       name, ratio, seg_counts[r], screen_errors[r]);

			/* The identical screen-pixel budget applies at every density. */
			CHECK(screen_errors[r] <= SCREEN_ERROR_LIMIT_PX);
		}
	}

	CHECK(first_valid >= 0);
	if (first_valid < 0) return;

	/* A high-density canvas must tessellate at least as finely as a
	 * low-density one for the same screen shape.  We compare segment counts,
	 * not exact values, so any valid subdivision scheme passes.  Ties are
	 * allowed: the recursive subdivider may land on the same count at adjacent
	 * ratios. */
	for (r = 1; r < N_RATIOS; ++r) {
		if (valid[r] && valid[first_valid])
			CHECK(seg_counts[r] >= seg_counts[first_valid]);
	}

	/* For a curve large enough to need subdivision at the lowest density,
	 * tripling the pixel density must add segments, because the device-space
	 * tolerance is divided by the ratio.  Loosely scheme-agnostic. */
	if (valid[N_RATIOS - 1] && seg_counts[first_valid] >= 2)
		CHECK(seg_counts[N_RATIOS - 1] > seg_counts[first_valid]);
}

static void test_quad_sharp_turn(NVGcontext* ctx)
{
	run_quad_across_ratios(ctx, "sharp-turn", &kSharpTurnQuad);
}

static void test_quad_long_shallow(NVGcontext* ctx)
{
	run_quad_across_ratios(ctx, "long-shallow", &kLongShallowQuad);
}

static void test_quad_diagonal(NVGcontext* ctx)
{
	run_quad_across_ratios(ctx, "diagonal", &kDiagonalQuad);
}

static void test_quad_bowl(NVGcontext* ctx)
{
	run_quad_across_ratios(ctx, "bowl", &kBowlQuad);
}

/* ------------------------------------------------------------------ */
/* Cubic tests (the primitive nvg__tesselateBezier actually receives)  */
/* ------------------------------------------------------------------ */

static void run_cubic_across_ratios(NVGcontext* ctx, const char* name,
                                    const CubicCurve* c)
{
	CubicCurve scaled;
	float poly[4096];
	float screen_errors[N_RATIOS];
	int seg_counts[N_RATIOS];
	int valid[N_RATIOS];
	float shape_size;
	int r, first_valid = -1;

	shape_size = cubic_shape_size(c);
	if (shape_size < 1.0f) shape_size = 1.0f;

	for (r = 0; r < N_RATIOS; ++r) {
		float ratio = kPixelRatios[r];
		int nverts = flatten_cubic(ctx, c, ratio, poly,
		                           (int)(sizeof(poly) / (2 * sizeof(float))));
		if (nverts < 2) {
			printf("    [%s] ratio %.1f: flattening produced %d vertices\n",
			       name, ratio, nverts);
			CHECK(nverts >= 2);
			valid[r] = 0;
			screen_errors[r] = 1e30f;
			seg_counts[r] = 0;
			continue;
		}
		valid[r] = 1;
		if (first_valid < 0) first_valid = r;
		seg_counts[r] = nverts - 1;

		scaled.p0[0] = c->p0[0] * ratio; scaled.p0[1] = c->p0[1] * ratio;
		scaled.c0[0] = c->c0[0] * ratio; scaled.c0[1] = c->c0[1] * ratio;
		scaled.c1[0] = c->c1[0] * ratio; scaled.c1[1] = c->c1[1] * ratio;
		scaled.p1[0] = c->p1[0] * ratio; scaled.p1[1] = c->p1[1] * ratio;

		check_polyline_structure(name, poly, nverts,
		                         scaled.p0, scaled.p1,
		                         shape_size * ratio,
		                         cubic_sample_wrap, &scaled);

		{
			float device_err = curve_to_polyline_error(
			    CURVE_SAMPLES, cubic_sample_wrap, &scaled, poly, nverts);
			screen_errors[r] = device_err / ratio;

			printf("    [%s] ratio %.1f: %3d segments, max screen error %.4f px\n",
			       name, ratio, seg_counts[r], screen_errors[r]);

			CHECK(screen_errors[r] <= SCREEN_ERROR_LIMIT_PX);
		}
	}

	CHECK(first_valid >= 0);
	if (first_valid < 0) return;

	for (r = 1; r < N_RATIOS; ++r) {
		if (valid[r] && valid[first_valid])
			CHECK(seg_counts[r] >= seg_counts[first_valid]);
	}

	if (valid[N_RATIOS - 1] && seg_counts[first_valid] >= 2)
		CHECK(seg_counts[N_RATIOS - 1] > seg_counts[first_valid]);
}

static void test_cubic_hairpin(NVGcontext* ctx)
{
	run_cubic_across_ratios(ctx, "cubic-hairpin", &kHairpinCubic);
}

static void test_cubic_long_shallow(NVGcontext* ctx)
{
	run_cubic_across_ratios(ctx, "cubic-long-shallow", &kLongShallowCubic);
}

/* A nearly straight curve is allowed to collapse into one segment; the error
 * must still be within budget either way.  This guards the early-exit branch of
 * the subdivider without mandating a particular segment count. */
static void test_almost_flat_quad(NVGcontext* ctx)
{
	QuadCurve q = {
		{ 0.0f, 0.0f },
		{ 50.0f, 0.15f },
		{ 100.0f, 0.0f }
	};
	float poly[256];
	int r;

	for (r = 0; r < N_RATIOS; ++r) {
		float ratio = kPixelRatios[r];
		QuadCurve scaled;
		int nverts = flatten_quad(ctx, &q, ratio, poly,
		                          (int)(sizeof(poly) / (2 * sizeof(float))));
		float device_err, screen_err;

		CHECK(nverts >= 2);
		if (nverts < 2) continue;

		scaled.p0[0] = q.p0[0] * ratio; scaled.p0[1] = q.p0[1] * ratio;
		scaled.c[0]  = q.c[0]  * ratio; scaled.c[1]  = q.c[1]  * ratio;
		scaled.p1[0] = q.p1[0] * ratio; scaled.p1[1] = q.p1[1] * ratio;

		device_err = curve_to_polyline_error(
		    CURVE_SAMPLES, quad_sample_wrap, &scaled, poly, nverts);
		screen_err = device_err / ratio;

		printf("    [almost-flat] ratio %.1f: %d segments, max screen error %.4f px\n",
		       ratio, nverts - 1, screen_err);
		CHECK(screen_err <= SCREEN_ERROR_LIMIT_PX);
	}
}

/* White-box contract: the flattening tolerance is the quarter-screen-pixel
 * budget divided by the device pixel ratio.  This scaling is the mechanism that
 * keeps the contour error constant in screen pixels as canvas density changes,
 * so pin it down explicitly.  Accesses ctx->tessTol directly because the test
 * translation unit includes nanovg.c and sees the internal struct. */
static void test_tolerance_scales_with_pixel_ratio(NVGcontext* ctx)
{
	const float ratios[] = { 1.0f, 1.25f, 1.5f, 2.0f, 2.5f, 3.0f, 4.0f };
	const float screen_budget = 0.25f;
	int i;

	for (i = 0; i < (int)(sizeof(ratios) / sizeof(ratios[0])); ++i) {
		float ratio = ratios[i];
		float expected;

		nvgBeginFrame(ctx, 640.0f, 480.0f, ratio);

		expected = screen_budget / ratio;
		printf("    ratio %.2f: tessTol %.5f (expected %.5f)\n",
		       ratio, ctx->tessTol, expected);
		CHECK(fabsf(ctx->tessTol - expected) <= 1e-6f);
	}

	/* Cross-check: doubling the ratio must halve the device-space tolerance. */
	nvgBeginFrame(ctx, 640.0f, 480.0f, 1.0f);
	{
		float tol_1 = ctx->tessTol;
		nvgBeginFrame(ctx, 640.0f, 480.0f, 2.0f);
		float tol_2 = ctx->tessTol;
		printf("    tessTol(1.0)=%.5f, tessTol(2.0)=%.5f, ratio %.4f\n",
		       tol_1, tol_2, tol_2 / tol_1);
		CHECK(fabsf((tol_2 / tol_1) - 0.5f) <= 1e-6f);
	}
}

/* ------------------------------------------------------------------ */
/* Entry point                                                         */
/* ------------------------------------------------------------------ */

int main(void)
{
	NVGcontext* ctx;
	int rc;

	ctx = make_headless_context();
	if (ctx == NULL) {
		printf("FATAL: could not create headless NVGcontext\n");
		return 2;
	}

	printf("Curve flattening contour tests (screen error limit = %.2f px)\n",
	       SCREEN_ERROR_LIMIT_PX);

	RUN_TEST(test_tolerance_scales_with_pixel_ratio(ctx));
	RUN_TEST(test_quad_sharp_turn(ctx));
	RUN_TEST(test_quad_long_shallow(ctx));
	RUN_TEST(test_quad_diagonal(ctx));
	RUN_TEST(test_quad_bowl(ctx));
	RUN_TEST(test_cubic_hairpin(ctx));
	RUN_TEST(test_cubic_long_shallow(ctx));
	RUN_TEST(test_almost_flat_quad(ctx));

	nvgDeleteInternal(ctx);

	printf("\n%d test(s) run, %d failed (%d failed assertion(s))\n",
	       g_tests_run, g_tests_failed, g_checks_failed);

	rc = (g_tests_failed == 0) ? 0 : 1;
	return rc;
}
