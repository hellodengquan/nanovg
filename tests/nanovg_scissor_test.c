//
// Integration tests for NanoVG rectangle clipping (scissor) through nested
// coordinate systems, modelled on a map editor: the outer map is rotated, the
// middle panel is sheared, and the inner legend is flipped.
//
// The tests drive the public NanoVG drawing API and observe the exact
// NVGscissor window and `fringe` that the library hands to the render backend
// for every fill/stroke. That NVGparams.renderFill/renderStroke boundary is the
// same seam used by nanovg_gl.h, so the recorded window plus the coverage model
// below describe what a real backend would rasterise.
//
// Expected behaviour is the documented nvgIntersectScissor convention: when a
// child layer is entered, the previous (still valid) window is transformed into
// the child's current coordinate space and replaced by its axis-aligned
// bounding box, which is then intersected with the child's own window. Because
// the parent window may be rotated/sheared relative to the child, every nesting
// level accumulates a small approximation; the visible region is the
// intersection accumulated over all ancestors.
//
// Build & run with `make -C tests`.
//

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "nanovg.h"

#define WINDOW_W 800.0f
#define WINDOW_H 600.0f

// Device pixel ratios exercised below. The scissor rectangle is expressed in
// window coordinates and must not depend on the ratio; only the width of the
// edge transition (fringe) is relative to the device pixel.
#define RATIO_HIDPI 2.75f
#define RATIO_LO 1.0f

static int g_failures = 0;

static void check_true(const char* what, int cond)
{
	if (!cond) {
		printf("  FAIL %s\n", what);
		g_failures++;
	}
}

static void check_near(const char* what, float got, float want, float eps)
{
	if (fabsf(got - want) > eps) {
		printf("  FAIL %s: got %.6f want %.6f (eps %.4f)\n", what, got, want, eps);
		g_failures++;
	}
}

//
// ---------------------------------------------------------------------------
// Recording render backend
// ---------------------------------------------------------------------------
//

enum {
	DRAW_FILL = 0,
	DRAW_STROKE = 1,
	DRAW_TRIANGLES = 2,
};

#define MAX_REC 64

typedef struct Rec {
	int kind;
	// Snapshot of the state passed to the backend at the moment of the draw.
	float scXf[6];
	float ext[2];
	float fringe;
	float strokeWidth;
	// Current object-space transform at draw time, captured by the test.
	float layerXf[6];
} Rec;

typedef struct Mock {
	Rec rec[MAX_REC];
	int n;
	float viewWidth, viewHeight, viewRatio;
	int nextTexture;
} Mock;

static void rec_draw(Mock* m, int kind, NVGscissor* sc, float fringe, float strokeWidth)
{
	Rec* r;
	if (m->n >= MAX_REC) return;
	r = &m->rec[m->n++];
	memset(r, 0, sizeof(*r));
	r->kind = kind;
	memcpy(r->scXf, sc->xform, sizeof(r->scXf));
	r->ext[0] = sc->extent[0];
	r->ext[1] = sc->extent[1];
	r->fringe = fringe;
	r->strokeWidth = strokeWidth;
}

static int mock_renderCreate(void* uptr)
{
	(void)uptr;
	return 1;
}

static int mock_renderCreateTexture(void* uptr, int type, int w, int h, int imageFlags, const unsigned char* data)
{
	Mock* m = (Mock*)uptr;
	(void)type; (void)w; (void)h; (void)imageFlags; (void)data;
	return ++m->nextTexture;
}

static int mock_renderDeleteTexture(void* uptr, int image)
{
	(void)uptr; (void)image;
	return 1;
}

static int mock_renderUpdateTexture(void* uptr, int image, int x, int y, int w, int h, const unsigned char* data)
{
	(void)uptr; (void)image; (void)x; (void)y; (void)w; (void)h; (void)data;
	return 1;
}

static int mock_renderGetTextureSize(void* uptr, int image, int* w, int* h)
{
	(void)uptr; (void)image;
	if (w) *w = 1;
	if (h) *h = 1;
	return 1;
}

static void mock_renderViewport(void* uptr, float width, float height, float devicePixelRatio)
{
	Mock* m = (Mock*)uptr;
	m->viewWidth = width;
	m->viewHeight = height;
	m->viewRatio = devicePixelRatio;
}

static void mock_renderCancel(void* uptr) { (void)uptr; }
static void mock_renderFlush(void* uptr) { (void)uptr; }

static void mock_renderFill(void* uptr, NVGpaint* paint, NVGcompositeOperationState op,
							NVGscissor* scissor, float fringe, const float* bounds,
							const NVGpath* paths, int npaths)
{
	Mock* m = (Mock*)uptr;
	(void)paint; (void)op; (void)bounds; (void)paths; (void)npaths;
	rec_draw(m, DRAW_FILL, scissor, fringe, 0.0f);
}

static void mock_renderStroke(void* uptr, NVGpaint* paint, NVGcompositeOperationState op,
							  NVGscissor* scissor, float fringe, float strokeWidth,
							  const NVGpath* paths, int npaths)
{
	Mock* m = (Mock*)uptr;
	(void)paint; (void)op; (void)paths; (void)npaths;
	rec_draw(m, DRAW_STROKE, scissor, fringe, strokeWidth);
}

static void mock_renderTriangles(void* uptr, NVGpaint* paint, NVGcompositeOperationState op,
								 NVGscissor* scissor, const NVGvertex* verts, int nverts, float fringe)
{
	Mock* m = (Mock*)uptr;
	(void)paint; (void)op; (void)verts; (void)nverts;
	rec_draw(m, DRAW_TRIANGLES, scissor, fringe, 0.0f);
}

static void mock_renderDelete(void* uptr) { (void)uptr; }

static NVGcontext* mock_create(Mock* m, int edgeAntiAlias)
{
	NVGparams params;
	memset(&params, 0, sizeof(params));
	params.userPtr = m;
	params.edgeAntiAlias = edgeAntiAlias;
	params.renderCreate = mock_renderCreate;
	params.renderCreateTexture = mock_renderCreateTexture;
	params.renderDeleteTexture = mock_renderDeleteTexture;
	params.renderUpdateTexture = mock_renderUpdateTexture;
	params.renderGetTextureSize = mock_renderGetTextureSize;
	params.renderViewport = mock_renderViewport;
	params.renderCancel = mock_renderCancel;
	params.renderFlush = mock_renderFlush;
	params.renderFill = mock_renderFill;
	params.renderStroke = mock_renderStroke;
	params.renderTriangles = mock_renderTriangles;
	params.renderDelete = mock_renderDelete;
	return nvgCreateInternal(&params);
}

// Capture the object-space transform that was active when record `idx` was
// produced. The transform is unchanged between setting the scissor and drawing.
static void capture_layer(Mock* m, NVGcontext* vg, int idx)
{
	if (idx >= 0 && idx < m->n)
		nvgCurrentTransform(vg, m->rec[idx].layerXf);
}

static void draw_rect(NVGcontext* vg, float x, float y, float w, float h, NVGcolor color)
{
	nvgBeginPath(vg);
	nvgRect(vg, x, y, w, h);
	nvgFillColor(vg, color);
	nvgFill(vg);
}

static void draw_rule(NVGcontext* vg, float x0, float y0, float x1, float y1, float width, NVGcolor color)
{
	nvgBeginPath(vg);
	nvgMoveTo(vg, x0, y0);
	nvgLineTo(vg, x1, y1);
	nvgStrokeWidth(vg, width);
	nvgStrokeColor(vg, color);
	nvgStroke(vg);
}

//
// ---------------------------------------------------------------------------
// Scissor geometry helpers
// ---------------------------------------------------------------------------
//

// The scissor rectangle in the coordinates of the layer that set it. The
// scissor xform is `translate(rect center) * layerXf`, so its extents stay
// aligned with the layer axes; only the center has to be pulled back.
static void rec_local_rect(const Rec* r, float out[4])
{
	float inv[6], cx, cy;
	nvgTransformInverse(inv, r->layerXf);
	nvgTransformPoint(&cx, &cy, inv, r->scXf[4], r->scXf[5]);
	out[0] = cx - r->ext[0];
	out[1] = cy - r->ext[1];
	out[2] = 2.0f * r->ext[0];
	out[3] = 2.0f * r->ext[1];
}

// Reference implementation of the documented convention: convert the previous
// scissor's four corners into the child layer space, take the axis-aligned
// bounding box, and intersect that box with the child's own rectangle.
static void prev_aabb_in_child(const Rec* prev, const float childXf[6], float out[4])
{
	static const float sign[4][2] = { {-1.0f, -1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f} };
	float inv[6];
	float minx = 1e30f, miny = 1e30f, maxx = -1e30f, maxy = -1e30f;
	int i;

	nvgTransformInverse(inv, childXf);
	for (i = 0; i < 4; i++) {
		float wx, wy, lx, ly;
		nvgTransformPoint(&wx, &wy, prev->scXf, sign[i][0] * prev->ext[0], sign[i][1] * prev->ext[1]);
		nvgTransformPoint(&lx, &ly, inv, wx, wy);
		if (lx < minx) minx = lx;
		if (ly < miny) miny = ly;
		if (lx > maxx) maxx = lx;
		if (ly > maxy) maxy = ly;
	}
	out[0] = minx;
	out[1] = miny;
	out[2] = maxx - minx;
	out[3] = maxy - miny;
}

static void model_intersect(const Rec* prev, const float childXf[6],
							float x, float y, float w, float h, float out[4])
{
	float a[4], minx, miny, maxx, maxy;
	prev_aabb_in_child(prev, childXf, a);
	minx = fmaxf(a[0], x);
	miny = fmaxf(a[1], y);
	maxx = fminf(a[0] + a[2], x + w);
	maxy = fminf(a[1] + a[3], y + h);
	out[0] = minx;
	out[1] = miny;
	out[2] = fmaxf(0.0f, maxx - minx);
	out[3] = fmaxf(0.0f, maxy - miny);
}

// The backend's scissor falloff (nanovg_gl.h `scissorMask`), evaluated for a
// point given in the scissor's own local coordinates. An unset scissor has
// negative extents and is fully open.
static float coverage_local(const Rec* r, float lx, float ly)
{
	float sx, sy, cx, cy;
	if (r->ext[0] < -0.5f || r->ext[1] < -0.5f)
		return 1.0f;
	sx = sqrtf(r->scXf[0] * r->scXf[0] + r->scXf[2] * r->scXf[2]) / r->fringe;
	sy = sqrtf(r->scXf[1] * r->scXf[1] + r->scXf[3] * r->scXf[3]) / r->fringe;
	cx = 0.5f - (fabsf(lx) - r->ext[0]) * sx;
	cy = 0.5f - (fabsf(ly) - r->ext[1]) * sy;
	if (cx < 0.0f) cx = 0.0f; else if (cx > 1.0f) cx = 1.0f;
	if (cy < 0.0f) cy = 0.0f; else if (cy > 1.0f) cy = 1.0f;
	return cx * cy;
}

// Check that an edge's transition is centred on the edge and is exactly one
// device pixel wide, independent of the device pixel ratio. `axis` 0 = the
// +X edge (lx = ext[0]), 1 = the +Y edge (ly = ext[1]).
static void check_edge_transition(const Rec* r, float ratio, int axis, const char* tag)
{
	float ex = r->ext[0];
	float ey = r->ext[1];
	float colnorm = (axis == 0)
		? sqrtf(r->scXf[0] * r->scXf[0] + r->scXf[2] * r->scXf[2])
		: sqrtf(r->scXf[1] * r->scXf[1] + r->scXf[3] * r->scXf[3]);
	// Local distance that spans half a device pixel.
	float halfPx = 0.5f * r->fringe / colnorm;
	float edgeCov, inCov, outCov, cov2in, cov2out;
	char buf[160];

	if (axis == 0) {
		edgeCov = coverage_local(r, ex, 0.0f);
		inCov = coverage_local(r, ex - halfPx, 0.0f);
		outCov = coverage_local(r, ex + halfPx, 0.0f);
		cov2in = coverage_local(r, ex - 2.0f * halfPx, 0.0f);
		cov2out = coverage_local(r, ex + 2.0f * halfPx, 0.0f);
	} else {
		edgeCov = coverage_local(r, 0.0f, ey);
		inCov = coverage_local(r, 0.0f, ey - halfPx);
		outCov = coverage_local(r, 0.0f, ey + halfPx);
		cov2in = coverage_local(r, 0.0f, ey - 2.0f * halfPx);
		cov2out = coverage_local(r, 0.0f, ey + 2.0f * halfPx);
	}

	snprintf(buf, sizeof(buf), "%s edge%d @edge coverage", tag, axis);
	check_near(buf, edgeCov, 0.5f, 0.01f);
	snprintf(buf, sizeof(buf), "%s edge%d inside 0.5px coverage", tag, axis);
	check_near(buf, inCov, 1.0f, 0.01f);
	snprintf(buf, sizeof(buf), "%s edge%d outside 0.5px coverage", tag, axis);
	check_near(buf, outCov, 0.0f, 0.01f);
	snprintf(buf, sizeof(buf), "%s edge%d inside 1.0px coverage", tag, axis);
	check_near(buf, cov2in, 1.0f, 0.01f);
	snprintf(buf, sizeof(buf), "%s edge%d outside 1.0px coverage", tag, axis);
	check_near(buf, cov2out, 0.0f, 0.01f);

	// The half-transition must correspond to exactly half a device pixel.
	snprintf(buf, sizeof(buf), "%s edge%d half-width in device px", tag, axis);
	check_near(buf, halfPx * colnorm * ratio, 0.5f, 1e-4f);
	// The backend fringe is the inverse device pixel ratio.
	snprintf(buf, sizeof(buf), "%s edge%d fringe*ratio", tag, axis);
	check_near(buf, r->fringe * ratio, 1.0f, 1e-5f);
}

static void check_rect(const Rec* r, const float want[4], const char* tag)
{
	static const char* comp[4] = { "x", "y", "w", "h" };
	float got[4];
	char buf[160];
	int i;

	rec_local_rect(r, got);
	for (i = 0; i < 4; i++) {
		snprintf(buf, sizeof(buf), "%s.%s", tag, comp[i]);
		check_near(buf, got[i], want[i], 2e-2f);
	}
}

static int same_window(const Rec* a, const Rec* b)
{
	int i;
	if (fabsf(a->ext[0] - b->ext[0]) > 1e-4f) return 0;
	if (fabsf(a->ext[1] - b->ext[1]) > 1e-4f) return 0;
	for (i = 0; i < 6; i++)
		if (fabsf(a->scXf[i] - b->scXf[i]) > 1e-3f) return 0;
	return 1;
}

//
// ---------------------------------------------------------------------------
// Scene geometry shared by the tests
//
// Map layer:   translate(420,320) * rotate(25deg), window (-200,-140,400,280)
// Panel layer: skewX(15deg) * translate(-36,24), window (-160,-100,500,280)
// Legend layer:scale(1,-1) * rotate(12deg),        window (-120,-200,600,450)
//
// The parent boxes are rotated/sheared relative to each child, so each level
// clips on some sides via the child window and on others via the parent AABB.
// ---------------------------------------------------------------------------
//

#define MAP_TX 420.0f
#define MAP_TY 320.0f
#define MAP_ROT 25.0f
#define MAP_WX (-200.0f)
#define MAP_WY (-140.0f)
#define MAP_WW 400.0f
#define MAP_WH 280.0f

#define PANEL_SKEW 15.0f
#define PANEL_TX (-36.0f)
#define PANEL_TY 24.0f
#define PANEL_WX (-160.0f)
#define PANEL_WY (-100.0f)
#define PANEL_WW 500.0f
#define PANEL_WH 280.0f

#define LEGEND_ROT 12.0f
#define LEGEND_WX (-120.0f)
#define LEGEND_WY (-200.0f)
#define LEGEND_WW 600.0f
#define LEGEND_WH 450.0f

static void enter_map(NVGcontext* vg)
{
	nvgTranslate(vg, MAP_TX, MAP_TY);
	nvgRotate(vg, nvgDegToRad(MAP_ROT));
}

static void enter_panel(NVGcontext* vg)
{
	nvgSkewX(vg, nvgDegToRad(PANEL_SKEW));
	nvgTranslate(vg, PANEL_TX, PANEL_TY);
}

static void enter_legend(NVGcontext* vg)
{
	nvgScale(vg, 1.0f, -1.0f);
	nvgRotate(vg, nvgDegToRad(LEGEND_ROT));
}

//
// ---------------------------------------------------------------------------
// Test 1: per-layer AABB accumulation and device-relative edge transition
// ---------------------------------------------------------------------------
//

static void run_three_layers(float ratio, Mock* m)
{
	NVGcontext* vg;

	memset(m, 0, sizeof(*m));
	m->nextTexture = 0;
	vg = mock_create(m, 1);

	nvgBeginFrame(vg, WINDOW_W, WINDOW_H, ratio);

	nvgSave(vg);
	enter_map(vg);
	nvgScissor(vg, MAP_WX, MAP_WY, MAP_WW, MAP_WH);
	draw_rect(vg, MAP_WX, MAP_WY, MAP_WW, MAP_WH, nvgRGBA(40, 90, 160, 255));
	capture_layer(m, vg, m->n - 1); // rec 0: map

	nvgSave(vg);
	enter_panel(vg);
	nvgIntersectScissor(vg, PANEL_WX, PANEL_WY, PANEL_WW, PANEL_WH);
	draw_rect(vg, PANEL_WX, PANEL_WY, PANEL_WW, PANEL_WH, nvgRGBA(200, 140, 40, 255));
	capture_layer(m, vg, m->n - 1); // rec 1: panel

	nvgSave(vg);
	enter_legend(vg);
	nvgIntersectScissor(vg, LEGEND_WX, LEGEND_WY, LEGEND_WW, LEGEND_WH);
	draw_rect(vg, LEGEND_WX, LEGEND_WY, LEGEND_WW, LEGEND_WH, nvgRGBA(60, 160, 90, 255));
	capture_layer(m, vg, m->n - 1); // rec 2: legend
	nvgRestore(vg);

	nvgRestore(vg);
	nvgRestore(vg);

	nvgEndFrame(vg);
	nvgDeleteInternal(vg);
}

static void test_nested_layers(void)
{
	Mock hi, lo;
	float panelWant[4], legendWant[4];
	float panelFixed[4] = { -160.0f, -100.0f, 433.5129f, 216.0f };
	float legendFixed[4] = { -120.0f, -170.3316f, 408.3271f, 301.4123f };
	const Rec *map, *panel, *legend;

	printf("test_nested_layers\n");

	run_three_layers(RATIO_HIDPI, &hi);
	run_three_layers(RATIO_LO, &lo);

	check_true("three draws recorded", hi.n == 3);
	if (hi.n != 3 || lo.n != 3) return;

	map = &hi.rec[0];
	panel = &hi.rec[1];
	legend = &hi.rec[2];

	// The outer map window is the plain rectangle; nothing above it.
	check_rect(map, (const float[]){ MAP_WX, MAP_WY, MAP_WW, MAP_WH }, "map window");

	// Entering the panel must produce intersection(panel window, AABB(map
	// window in panel space)) -- both the child window (left/top) and the
	// parent AABB (right/bottom) bind here.
	check_true("panel draw is a fill", panel->kind == DRAW_FILL);
	model_intersect(map, panel->layerXf, PANEL_WX, PANEL_WY, PANEL_WW, PANEL_WH, panelWant);
	check_rect(panel, panelWant, "panel window vs convention");
	check_rect(panel, panelFixed, "panel window vs independent values");
	// The parent AABB really is tighter than the child window on the right
	// and bottom, i.e. the nesting level changes the visible region.
	check_true("panel parent clips right", panel->ext[0] * 2.0f < PANEL_WW - 50.0f);
	check_true("panel parent clips bottom", panel->ext[1] * 2.0f < PANEL_WH - 50.0f);

	// Entering the legend must intersect with the AABB of the *panel* window
	// (not the panel's own clip rectangle), accumulating the approximation.
	model_intersect(panel, legend->layerXf, LEGEND_WX, LEGEND_WY, LEGEND_WW, LEGEND_WH, legendWant);
	check_rect(legend, legendWant, "legend window vs convention");
	check_rect(legend, legendFixed, "legend window vs independent values");

	// The accumulated window must be visibly smaller than the legend window
	// that would result from clipping only against the legend itself.
	{
		float got[4];
		rec_local_rect(legend, got);
		check_true("accumulated width differs from naive", got[2] < LEGEND_WW - 100.0f);
		check_true("accumulated height differs from naive", got[3] < LEGEND_WH - 100.0f);
	}

	// Edge transitions: one device pixel wide, centred on the window edge,
	// for every layer. This is checked against the ratio used for that run.
	check_edge_transition(map, RATIO_HIDPI, 0, "map");
	check_edge_transition(map, RATIO_HIDPI, 1, "map");
	check_edge_transition(panel, RATIO_HIDPI, 0, "panel");
	check_edge_transition(panel, RATIO_HIDPI, 1, "panel");
	check_edge_transition(legend, RATIO_HIDPI, 0, "legend");
	check_edge_transition(legend, RATIO_HIDPI, 1, "legend");

	// The window lives in window coordinates: it must be identical across
	// device pixel ratios, while the fringe follows the pixel density.
	check_true("map window ratio independent", same_window(&hi.rec[0], &lo.rec[0]));
	check_true("panel window ratio independent", same_window(&hi.rec[1], &lo.rec[1]));
	check_true("legend window ratio independent", same_window(&hi.rec[2], &lo.rec[2]));
	check_near("hi fringe", hi.rec[0].fringe, 1.0f / RATIO_HIDPI, 1e-6f);
	check_near("lo fringe", lo.rec[0].fringe, 1.0f / RATIO_LO, 1e-6f);
	// The same 0.5-device-pixel offset yields the same coverage under the low
	// ratio, because the local distance is scaled by that ratio's fringe.
	check_edge_transition(&lo.rec[2], RATIO_LO, 0, "legend@lo");
	check_edge_transition(&lo.rec[2], RATIO_LO, 1, "legend@lo");
}

//
// ---------------------------------------------------------------------------
// Test 2: submission-time window/coverage across siblings, a temporary
//         unclipped badge and a restored map
// ---------------------------------------------------------------------------
//

static void run_siblings_and_restore(Mock* m)
{
	NVGcontext* vg;

	memset(m, 0, sizeof(*m));
	m->nextTexture = 0;
	vg = mock_create(m, 1);

	nvgBeginFrame(vg, WINDOW_W, WINDOW_H, RATIO_HIDPI);

	// Map scope.
	nvgSave(vg);
	enter_map(vg);
	nvgScissor(vg, MAP_WX, MAP_WY, MAP_WW, MAP_WH);
	draw_rect(vg, MAP_WX, MAP_WY, MAP_WW, MAP_WH, nvgRGBA(40, 90, 160, 255));
	capture_layer(m, vg, m->n - 1); // 0: map

	// Panel scope.
	nvgSave(vg);
	enter_panel(vg);
	nvgIntersectScissor(vg, PANEL_WX, PANEL_WY, PANEL_WW, PANEL_WH);
	draw_rect(vg, PANEL_WX, PANEL_WY, PANEL_WW, PANEL_WH, nvgRGBA(200, 140, 40, 255));
	capture_layer(m, vg, m->n - 1); // 1: first panel item

	// A sibling panel whose own window lies entirely outside the current
	// clip collapses to the empty set.
	nvgSave(vg);
	nvgIntersectScissor(vg, 100000.0f, 100000.0f, 50.0f, 50.0f);
	draw_rect(vg, 100000.0f, 100000.0f, 50.0f, 50.0f, nvgRGBA(1, 1, 1, 255));
	capture_layer(m, vg, m->n - 1); // 2: empty sibling panel
	nvgRestore(vg);                 // back to the first panel's clip

	// Legend scope.
	nvgSave(vg);
	enter_legend(vg);
	nvgIntersectScissor(vg, LEGEND_WX, LEGEND_WY, LEGEND_WW, LEGEND_WH);
	draw_rect(vg, LEGEND_WX, LEGEND_WY, LEGEND_WW, LEGEND_WH, nvgRGBA(60, 160, 90, 255));
	capture_layer(m, vg, m->n - 1); // 3: legend item

	// Badge: temporarily lift clipping, then return to the legend clip.
	nvgSave(vg);
	nvgResetScissor(vg);
	draw_rect(vg, -40.0f, -40.0f, 80.0f, 80.0f, nvgRGBA(255, 255, 255, 255));
	capture_layer(m, vg, m->n - 1); // 4: unclipped badge
	nvgRestore(vg);                 // legend clip restored

	draw_rect(vg, -80.0f, -60.0f, 120.0f, 90.0f, nvgRGBA(60, 200, 120, 255));
	capture_layer(m, vg, m->n - 1); // 5: next legend item
	draw_rule(vg, -100.0f, 0.0f, 100.0f, 0.0f, 3.0f, nvgRGBA(20, 20, 20, 255));
	capture_layer(m, vg, m->n - 1); // 6: legend rule (stroke)
	nvgRestore(vg);                 // back to panel scope

	draw_rect(vg, -120.0f, -80.0f, 200.0f, 120.0f, nvgRGBA(210, 160, 60, 255));
	capture_layer(m, vg, m->n - 1); // 7: next panel item
	nvgRestore(vg);                 // back to map scope

	draw_rect(vg, MAP_WX, MAP_WY, MAP_WW, MAP_WH, nvgRGBA(40, 90, 160, 255));
	capture_layer(m, vg, m->n - 1); // 8: restored map

	nvgRestore(vg);
	nvgEndFrame(vg);
	nvgDeleteInternal(vg);
}

static void test_siblings_and_restore(void)
{
	Mock m;
	const Rec *map, *panel, *empty, *legend, *badge, *legendNext, *legendRule, *panelNext, *mapRestored;
	float panelWant[4], legendWant[4], mapLocal[4];
	float panelFixed[4] = { -160.0f, -100.0f, 433.5129f, 216.0f };
	float legendFixed[4] = { -120.0f, -170.3316f, 408.3271f, 301.4123f };

	printf("test_siblings_and_restore\n");

	run_siblings_and_restore(&m);

	check_true("nine draws recorded", m.n == 9);
	if (m.n != 9) return;

	map = &m.rec[0];
	panel = &m.rec[1];
	empty = &m.rec[2];
	legend = &m.rec[3];
	badge = &m.rec[4];
	legendNext = &m.rec[5];
	legendRule = &m.rec[6];
	panelNext = &m.rec[7];
	mapRestored = &m.rec[8];

	// Map and first panel as before.
	check_rect(map, (const float[]){ MAP_WX, MAP_WY, MAP_WW, MAP_WH }, "map window");
	model_intersect(map, panel->layerXf, PANEL_WX, PANEL_WY, PANEL_WW, PANEL_WH, panelWant);
	check_rect(panel, panelWant, "panel window vs convention");
	check_rect(panel, panelFixed, "panel window vs independent values");

	// The sibling panel is clipped to the empty set: zero extent in both axes,
	// yet the draw is still submitted with that (empty) window.
	check_true("empty sibling is a draw", empty->kind == DRAW_FILL);
	check_near("empty sibling extent x", empty->ext[0], 0.0f, 1e-6f);
	check_near("empty sibling extent y", empty->ext[1], 0.0f, 1e-6f);

	// The legend inherits the *panel's* window; all four edges bind through
	// the accumulated AABB and the legend's own window.
	model_intersect(panel, legend->layerXf, LEGEND_WX, LEGEND_WY, LEGEND_WW, LEGEND_WH, legendWant);
	check_rect(legend, legendWant, "legend window vs convention");
	check_rect(legend, legendFixed, "legend window vs independent values");
	check_edge_transition(legend, RATIO_HIDPI, 0, "legend");
	check_edge_transition(legend, RATIO_HIDPI, 1, "legend");

	// The badge is drawn with scissoring disabled: the backend receives the
	// disabled state (negative extents) and full coverage everywhere.
	check_true("badge is a draw", badge->kind == DRAW_FILL);
	check_true("badge scissor is disabled", badge->ext[0] < -0.5f || badge->ext[1] < -0.5f);
	check_near("badge coverage at origin", coverage_local(badge, 0.0f, 0.0f), 1.0f, 1e-6f);
	check_near("badge coverage far outside", coverage_local(badge, 1e5f, -1e5f), 1.0f, 1e-6f);

	// Returning to the legend restores exactly the previous window and edge
	// coverage: the draw submitted after the badge is unaffected by it.
	check_true("legend next keeps window", same_window(legendNext, legend));
	check_near("legend next fringe", legendNext->fringe, legend->fringe, 1e-6f);
	check_edge_transition(legendNext, RATIO_HIDPI, 0, "legendNext");
	check_edge_transition(legendNext, RATIO_HIDPI, 1, "legendNext");

	// Strokes carry the same submission-time window and coverage.
	check_true("legend rule is a stroke", legendRule->kind == DRAW_STROKE);
	check_true("legend rule keeps window", same_window(legendRule, legend));
	check_true("legend rule has positive width", legendRule->strokeWidth > 0.0f);
	check_edge_transition(legendRule, RATIO_HIDPI, 0, "legendRule");
	check_edge_transition(legendRule, RATIO_HIDPI, 1, "legendRule");

	// Back on the panel, the next item is clipped by the panel window again,
	// unaffected by the empty sibling or by the legend detour.
	check_true("panel next is a fill", panelNext->kind == DRAW_FILL);
	check_true("panel next keeps window", same_window(panelNext, panel));
	check_edge_transition(panelNext, RATIO_HIDPI, 0, "panelNext");
	check_edge_transition(panelNext, RATIO_HIDPI, 1, "panelNext");

	// The restored map is drawn against its own full boundary, not the empty
	// sibling's and not the panel's.
	check_true("map restored is a fill", mapRestored->kind == DRAW_FILL);
	check_true("map restored keeps window", same_window(mapRestored, map));
	rec_local_rect(mapRestored, mapLocal);
	check_rect(mapRestored, (const float[]){ MAP_WX, MAP_WY, MAP_WW, MAP_WH }, "map restored window");
	// Inside the map window is fully covered; outside it is fully clipped,
	// unlike the empty sibling.
	check_near("map restored coverage at center", coverage_local(mapRestored, 0.0f, 0.0f), 1.0f, 1e-6f);
	check_near("map restored coverage beyond right", coverage_local(mapRestored, MAP_WW, 0.0f), 0.0f, 1e-6f);
}

int main(void)
{
	test_nested_layers();
	test_siblings_and_restore();

	if (g_failures != 0) {
		printf("\n%d check(s) failed\n", g_failures);
		return 1;
	}
	printf("\nall scissor integration checks passed\n");
	return 0;
}
