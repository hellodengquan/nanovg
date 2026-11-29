/*
 * Integration tests: gradient "light" paints on a stage backdrop.
 *
 * Every test renders a complete frame through the real NanoVG OpenGL 3
 * backend into an off-screen framebuffer, reads the pixels back, and compares
 * them against values computed independently from the documented paint /
 * compositing model.  No NanoVG internal representation is inspected.
 *
 * The scene the tests model:
 *
 *   - The lighting layer paints with gradients whose two endpoint alphas
 *     differ (inner vs. outer stop).
 *   - Within one frame the animator hangs one and the same gradient brush (a
 *     single NVGpaint value) on two lamps, positions each lamp, and only then
 *     moves the backdrop.  nvgFillPaint() captures the paint in the coordinate
 *     system active when the brush was hung, so each lamp keeps the colour
 *     field defined by its own local coordinates.
 *   - Shearing or mirroring the backdrop afterwards moves the illuminated
 *     geometry but must not move the iso-colour lines of the linear band or of
 *     the circular halo; those stay wherever the lamp was placed.
 *   - Two beams may shine on the same translucent backdrop.  Overlap colours
 *     must be reproducible from each beam's gradient weight at the pixel, the
 *     premultiplied endpoint colours, and the layer draw order.
 *   - Dimming a lamp later must not retroactively change light spots that were
 *     already rasterised earlier in the frame.
 *
 * The framebuffer is RGBA8 and reads back premultiplied alpha, which is the
 * representation the compositing math below works in.
 */

#include <stdarg.h>
#include <string.h>

#include "nvgt_harness.h"

/* ------------------------------------------------------------------ */
/* Independent model of the paint / compositing math                   */
/* ------------------------------------------------------------------ */

/* Premultiplied colour, floats in [0,1]. */
typedef struct {
	double r, g, b, a;
} PM;

/* Straight (non-premultiplied) NVGcolor -> premultiplied. */
static PM pm_of(NVGcolor c)
{
	PM p;
	p.r = (double)c.r * (double)c.a;
	p.g = (double)c.g * (double)c.a;
	p.b = (double)c.b * (double)c.a;
	p.a = (double)c.a;
	return p;
}

/* The fragment shader premultiplies both stops and interpolates them linearly
 * in the gradient weight w (0 at the inner/start stop, 1 at the outer/end). */
static PM pm_mix(PM inner, PM outer, double w)
{
	PM c;
	if (w < 0.0) w = 0.0;
	if (w > 1.0) w = 1.0;
	c.r = inner.r * (1.0 - w) + outer.r * w;
	c.g = inner.g * (1.0 - w) + outer.g * w;
	c.b = inner.b * (1.0 - w) + outer.b * w;
	c.a = inner.a * (1.0 - w) + outer.a * w;
	return c;
}

/* Source-over in premultiplied space, the default NanoVG composite. */
static PM pm_over(PM src, PM dst)
{
	PM c;
	double k = 1.0 - src.a;
	c.r = src.r + dst.r * k;
	c.g = src.g + dst.g * k;
	c.b = src.b + dst.b * k;
	c.a = src.a + dst.a * k;
	return c;
}

static PM pm_scale(PM c, double s)
{
	PM o;
	o.r = c.r * s;
	o.g = c.g * s;
	o.b = c.b * s;
	o.a = c.a * s;
	return o;
}

static double clamp01(double v)
{
	if (v < 0.0) return 0.0;
	if (v > 1.0) return 1.0;
	return v;
}

/* Weight of a linear gradient whose start/end stops live at (sx,sy)/(ex,ey)
 * in global space.  Iso-colour lines are perpendicular to the axis, so the
 * weight depends only on the projection onto the axis.  (The shader clamps a
 * signed distance with a feather equal to the axis length, which reduces to
 * exactly this projection for an axis at least 1px long.) */
static double linear_weight(double px, double py,
							double sx, double sy, double ex, double ey)
{
	double dx = ex - sx;
	double dy = ey - sy;
	double len2 = dx * dx + dy * dy;

	if (len2 < 1e-9)
		return 0.0;
	return clamp01(((px - sx) * dx + (py - sy) * dy) / len2);
}

/* Weight of a radial gradient at a point.  The halo paint is hung under a
 * pure translation, so its iso-colour lines are circles about (cx,cy).  The
 * shader maps the radius range [inr,outr] onto [0,1] with a feather of
 * max(1, outr-inr), i.e. exactly the radius range when it is >= 1px. */
static double radial_weight(double px, double py,
							double cx, double cy, double inr, double outr)
{
	double dx = px - cx;
	double dy = py - cy;
	double d = sqrt(dx * dx + dy * dy);
	if (outr - inr < 1e-9)
		return 0.0;
	return clamp01((d - inr) / (outr - inr));
}

/* ------------------------------------------------------------------ */
/* 2D affine transforms (same layout as NanoVG's float[6])             */
/* ------------------------------------------------------------------ */

typedef struct {
	double a, b, c, d, e, f; /* x' = a x + c y + e ; y' = b x + d y + f */
} Aff;

static Aff aff_identity(void)
{
	Aff m;
	m.a = 1; m.b = 0; m.c = 0; m.d = 1; m.e = 0; m.f = 0;
	return m;
}

static Aff aff_inverse(const Aff* m)
{
	float in[6], out[6];
	Aff r;
	in[0] = (float)m->a; in[1] = (float)m->b;
	in[2] = (float)m->c; in[3] = (float)m->d;
	in[4] = (float)m->e; in[5] = (float)m->f;
	nvgTransformInverse(out, in);
	r.a = out[0]; r.b = out[1];
	r.c = out[2]; r.d = out[3];
	r.e = out[4]; r.f = out[5];
	return r;
}

static void aff_apply(const Aff* m, double x, double y, double* ox, double* oy)
{
	*ox = m->a * x + m->c * y + m->e;
	*oy = m->b * x + m->d * y + m->f;
}

static void aff_give_nvg(const Aff* m, float out[6])
{
	out[0] = (float)m->a; out[1] = (float)m->b;
	out[2] = (float)m->c; out[3] = (float)m->d;
	out[4] = (float)m->e; out[5] = (float)m->f;
}

/* ------------------------------------------------------------------ */
/* Assertions                                                          */
/* ------------------------------------------------------------------ */

static void check_pm(NVGTTest* t, const NVGTImage* img, int x, int y, PM expected,
					 double tol, const char* what)
{
	float got[4];
	double d[4];
	double worst;
	int i;

	t->checks++;
	nvgt_color_at(img, x, y, got);
	d[0] = fabs(got[0] - expected.r);
	d[1] = fabs(got[1] - expected.g);
	d[2] = fabs(got[2] - expected.b);
	d[3] = fabs(got[3] - expected.a);
	worst = d[0];
	for (i = 1; i < 4; i++)
		if (d[i] > worst) worst = d[i];

	if (worst > tol) {
		nvgt_fail(t, __FILE__, __LINE__,
				  "%s at (%d,%d): got rgba(%.4f,%.4f,%.4f,%.4f), "
				  "expected (%.4f,%.4f,%.4f,%.4f) +/- %.4f (worst %.4f)",
				  what, x, y, got[0], got[1], got[2], got[3],
				  expected.r, expected.g, expected.b, expected.a, tol, worst);
	}
}

/* ------------------------------------------------------------------ */
/* Scene constants shared by the tests                                 */
/* ------------------------------------------------------------------ */

#define CANVAS_W 640
#define CANVAS_H 480

/* Colours with deliberately different endpoint alphas. */
static NVGcolor warm_in(void)  { return nvgRGBAf(1.00f, 0.86f, 0.55f, 0.90f); }
static NVGcolor warm_out(void) { return nvgRGBAf(0.20f, 0.34f, 0.95f, 0.05f); }
static NVGcolor cool_in(void)  { return nvgRGBAf(0.55f, 1.00f, 0.72f, 0.80f); }
static NVGcolor cool_out(void) { return nvgRGBAf(1.00f, 0.42f, 0.18f, 0.10f); }
static NVGcolor halo_in(void)  { return nvgRGBAf(1.00f, 0.95f, 0.80f, 0.85f); }
static NVGcolor halo_out(void) { return nvgRGBAf(0.30f, 0.55f, 1.00f, 0.00f); }

static const double TOL = 0.012; /* 8-bit readback + shader precision */

/* The stage panel every scene paints on, in stage-local coordinates.  It is
 * deliberately smaller than the canvas so shear/mirror/translation visibly
 * move the illuminated geometry. */
static const double PANEL_X0 = 40.0;
static const double PANEL_Y0 = 40.0;
static const double PANEL_X1 = 420.0;
static const double PANEL_Y1 = 440.0;

/* Margin (stage units) kept clear of panel edges, so antialiased boundary
 * pixels are neither required to be fully lit nor fully transparent. */
#define PANEL_MARGIN 14.0

static int point_in_panel(double u, double v)
{
	return u >= PANEL_X0 + PANEL_MARGIN && u <= PANEL_X1 - PANEL_MARGIN &&
		   v >= PANEL_Y0 + PANEL_MARGIN && v <= PANEL_Y1 - PANEL_MARGIN;
}

static int point_outside_panel(double u, double v)
{
	return u < PANEL_X0 - PANEL_MARGIN || u > PANEL_X1 + PANEL_MARGIN ||
		   v < PANEL_Y0 - PANEL_MARGIN || v > PANEL_Y1 + PANEL_MARGIN;
}

/* A huge rectangle in whatever coordinate system is current, so the shape
 * keeps covering the whole canvas. */
static void fill_huge_rect(NVGcontext* vg)
{
	nvgBeginPath(vg);
	nvgRect(vg, -4000.0f, -4000.0f, 8000.0f, 8000.0f);
	nvgFill(vg);
}

/* ------------------------------------------------------------------ */
/* Whole-frame check against a light field                             */
/* ------------------------------------------------------------------ */

/* Field value (premultiplied colour) at a global/screen point. */
typedef PM (*FieldFn)(double x, double y, void* user);

/* Walks a grid over the frame.  For every sample, the stage coordinate is the
 * screen point pulled back through the backdrop transform:
 *   - inside the panel  -> the pixel must show the light field at the screen
 *                          point (iso-colour lines are pinned to the lamps);
 *   - outside the panel -> the pixel must be untouched (transparent black);
 *   - near an edge      -> skipped (antialiasing).
 * This validates the whole silhouette of the moved backdrop *and* the colour
 * field inside it, rather than a handful of hand-picked pixels. */
static void check_panel_frame(NVGTTest* t, const NVGTImage* img,
							  const Aff* backdrop, FieldFn fn, void* user,
							  const char* label, int* lit_samples)
{
	Aff inv = aff_inverse(backdrop);
	const PM clear = { 0.0, 0.0, 0.0, 0.0 };
	int sx, sy;

	if (lit_samples != NULL)
		*lit_samples = 0;

	for (sy = 10; sy < img->h; sy += 20) {
		for (sx = 10; sx < img->w; sx += 20) {
			double px = (double)sx + 0.5;
			double py = (double)sy + 0.5;
			double u, v;

			aff_apply(&inv, px, py, &u, &v);
			if (point_in_panel(u, v)) {
				PM e = fn(px, py, user);
				check_pm(t, img, sx, sy, e, TOL, label);
				if (lit_samples != NULL && e.a > 0.05)
					(*lit_samples)++;
			} else if (point_outside_panel(u, v)) {
				check_pm(t, img, sx, sy, clear, TOL, label);
			}
		}
	}
}

/* Counts grid points whose panel membership differs between two backdrops;
 * proves the backdrop transform really moved the lit geometry. */
static int panel_membership_difference(const Aff* a, const Aff* b)
{
	Aff ia = aff_inverse(a);
	Aff ib = aff_inverse(b);
	int sx, sy, n = 0;
	for (sy = 10; sy < CANVAS_H; sy += 20) {
		for (sx = 10; sx < CANVAS_W; sx += 20) {
			double px = (double)sx + 0.5;
			double py = (double)sy + 0.5;
			double ua, va, ub, vb;
			int ina, inb;
			aff_apply(&ia, px, py, &ua, &va);
			aff_apply(&ib, px, py, &ub, &vb);
			ina = point_in_panel(ua, va);
			inb = point_in_panel(ub, vb);
			if (ina != inb)
				n++;
		}
	}
	return n;
}

/* ================================================================== */
/* Test 1: one brush, two lamps, stage moved afterwards               */
/* ================================================================== */

typedef struct {
	NVGpaint brush_a;
	NVGpaint brush_b;
	double ax, ay, bx, by;
	double stage_dx, stage_dy;
	double grad_len;
	int both;
	int finite_stage;
} TwoLampDraw;

/* Draws one lamp's full-canvas band: the brush is hung while the lamp
 * transform is active, then the stage is moved, then the band is drawn. */
static void draw_lamp_band(NVGcontext* vg, NVGpaint p,
						   double lx, double ly,
						   double stage_dx, double stage_dy)
{
	nvgSave(vg);
	nvgTranslate(vg, (float)lx, (float)ly);             /* position the lamp */
	nvgFillPaint(vg, p);                                 /* hang the brush    */
	nvgTranslate(vg, (float)stage_dx, (float)stage_dy);  /* move the stage    */
	fill_huge_rect(vg);
	nvgRestore(vg);
}

/* Lights the finite stage panel with each lamp in turn: hang the lamp's brush
 * while its transform is active, then move to stage coordinates and draw the
 * panel.  Both lamps light the same panel, so the panel is painted twice and
 * the second beam composites over the first. */
static void draw_two_lamp_panel(NVGcontext* vg, void* user)
{
	TwoLampDraw* d = (TwoLampDraw*)user;
	double lamps[2][2];
	NVGpaint brushes[2];
	int i;

	lamps[0][0] = d->ax; lamps[0][1] = d->ay; brushes[0] = d->brush_a;
	lamps[1][0] = d->bx; lamps[1][1] = d->by; brushes[1] = d->brush_b;

	for (i = 0; i < 2; i++) {
		nvgSave(vg);
		nvgTranslate(vg, (float)lamps[i][0], (float)lamps[i][1]); /* lamp  */
		nvgFillPaint(vg, brushes[i]);                              /* hang  */
		nvgResetTransform(vg);
		nvgTranslate(vg, (float)d->stage_dx, (float)d->stage_dy);  /* stage */
		nvgBeginPath(vg);
		nvgRect(vg, (float)PANEL_X0, (float)PANEL_Y0,
				(float)(PANEL_X1 - PANEL_X0), (float)(PANEL_Y1 - PANEL_Y0));
		nvgFill(vg);
		nvgRestore(vg);
	}
}

static void draw_two_lamps(NVGcontext* vg, void* user)
{
	TwoLampDraw* d = (TwoLampDraw*)user;
	if (d->finite_stage) {
		draw_two_lamp_panel(vg, user);
		return;
	}
	draw_lamp_band(vg, d->brush_a, d->ax, d->ay, d->stage_dx, d->stage_dy);
	if (d->both)
		draw_lamp_band(vg, d->brush_b, d->bx, d->by, d->stage_dx, d->stage_dy);
}

static PM lamp_field(double px, double py, double lx, double ly,
					 double grad_len, NVGcolor inner, NVGcolor outer)
{
	double w = linear_weight(px, py, lx, ly, lx + grad_len, ly);
	return pm_mix(pm_of(inner), pm_of(outer), w);
}

typedef struct {
	double ax, ay, bx, by, grad_len;
} TwoLampFields;

static PM field_two_lamps(double px, double py, void* user)
{
	TwoLampFields* f = (TwoLampFields*)user;
	PM a = lamp_field(px, py, f->ax, f->ay, f->grad_len, warm_in(), warm_out());
	PM b = lamp_field(px, py, f->bx, f->by, f->grad_len, warm_in(), warm_out());
	return pm_over(b, a); /* B is drawn after A */
}

static void test_same_brush_two_lamps(NVGTTest* t)
{
	const double L = 140.0;
	const double AX = 110.0, AY = 240.0;
	const double BX = 320.0, BY = 240.0;
	const int probes[][2] = {
		{ 100, 80 }, { 130, 240 }, { 190, 400 }, { 255, 160 },
		{ 330, 320 }, { 450, 120 }, { 500, 240 }, { 560, 400 }, { 620, 80 }
	};
	NVGcontext* vg = nvgt_create(CANVAS_W, CANVAS_H);
	NVGTImage img;
	TwoLampDraw d;
	int i;

	if (vg == NULL) {
		t->checks++;
		nvgt_fail(t, __FILE__, __LINE__, "could not create NanoVG GL3 context");
		return;
	}

	/* A single brush value, created once.  It is hung unchanged on both lamps;
	 * only the transform active at nvgFillPaint() time differs. */
	memset(&d, 0, sizeof(d));
	d.brush_a = nvgLinearGradient(vg, 0.0f, 0.0f, (float)L, 0.0f, warm_in(), warm_out());
	d.brush_b = d.brush_a;
	d.ax = AX; d.ay = AY; d.bx = BX; d.by = BY;
	d.grad_len = L;

	/* 1a. Lamp A alone: colours must follow A's local coordinates. */
	d.both = 0;
	nvgt_render(vg, draw_two_lamps, &d, &img);
	for (i = 0; i < (int)(sizeof(probes) / sizeof(probes[0])); i++) {
		int x = probes[i][0], y = probes[i][1];
		PM e = lamp_field(x, y, AX, AY, L, warm_in(), warm_out());
		check_pm(t, &img, x, y, e, TOL, "lamp A band colour");
	}
	nvgt_image_free(&img);

	/* 1b. Lamp B alone: the same paint value now anchors at B. */
	d.ax = BX; d.ay = BY;   /* reuse the same drawing helper for lamp B */
	nvgt_render(vg, draw_two_lamps, &d, &img);
	for (i = 0; i < (int)(sizeof(probes) / sizeof(probes[0])); i++) {
		int x = probes[i][0], y = probes[i][1];
		PM e = lamp_field(x, y, BX, BY, L, warm_in(), warm_out());
		check_pm(t, &img, x, y, e, TOL, "lamp B band colour");
	}
	nvgt_image_free(&img);

	/* 1c. Both lamps, same brush, one frame.  The bands cover the whole
	 * canvas and are drawn A then B, so every pixel is an overlap and must
	 * be reproducible from both weights. */
	d.ax = AX; d.ay = AY;
	d.both = 1;
	nvgt_render(vg, draw_two_lamps, &d, &img);
	for (i = 0; i < (int)(sizeof(probes) / sizeof(probes[0])); i++) {
		int x = probes[i][0], y = probes[i][1];
		PM a = lamp_field(x, y, AX, AY, L, warm_in(), warm_out());
		PM b = lamp_field(x, y, BX, BY, L, warm_in(), warm_out());
		PM e = pm_over(b, a); /* B drawn on top of A */
		check_pm(t, &img, x, y, e, TOL, "two-lamp overlap colour");
	}

	/* 1d. Both lamps hung first, then the stage is translated.  The finite
	 * panel's silhouette moves with the stage, while the light field (the
	 * iso-colour lines of both bands) stays pinned to the lamp positions. */
	{
		const double SDX = 35.0, SDY = -28.0;
		Aff stage = aff_identity();
		TwoLampFields f;
		int lit = 0;

		stage.e = SDX;
		stage.f = SDY;

		f.ax = AX; f.ay = AY; f.bx = BX; f.by = BY; f.grad_len = L;

		d.finite_stage = 1;
		d.stage_dx = SDX;
		d.stage_dy = SDY;
		nvgt_render(vg, draw_two_lamps, &d, &img);

		check_panel_frame(t, &img, &stage, field_two_lamps, &f,
						  "stage-translated two-lamp frame", &lit);

		/* The frame must not be vacuous: plenty of lit samples, and the
		 * translation must have changed which pixels are lit. */
		t->checks++;
		if (lit < 50)
			nvgt_fail(t, __FILE__, __LINE__,
					  "only %d lit samples after moving the stage; scene is empty", lit);
		{
			Aff id = aff_identity();
			t->checks++;
			if (panel_membership_difference(&stage, &id) == 0)
				nvgt_fail(t, __FILE__, __LINE__,
						  "moving the stage did not change the lit silhouette");
		}

		nvgt_image_free(&img);
	}

	nvgt_destroy(vg);
}

/* ================================================================== */
/* Test 2: iso-colour lines stay with the lamps under shear and mirror */
/* ================================================================== */

typedef enum {
	BACKDROP_IDENTITY = 0,
	BACKDROP_SKEW_X,
	BACKDROP_SKEW_Y,
	BACKDROP_MIRROR_X,
	BACKDROP_MIRROR_Y
} BackdropXform;

static const char* backdrop_name(BackdropXform x)
{
	switch (x) {
	case BACKDROP_SKEW_X:   return "skewX";
	case BACKDROP_SKEW_Y:   return "skewY";
	case BACKDROP_MIRROR_X: return "mirrorX";
	case BACKDROP_MIRROR_Y: return "mirrorY";
	default:                return "identity";
	}
}

static Aff backdrop_matrix(BackdropXform x)
{
	Aff m = aff_identity();
	switch (x) {
	case BACKDROP_SKEW_X:   /* x' = x + 0.45*y            */
		m.c = 0.45;
		break;
	case BACKDROP_SKEW_Y:   /* y' = y - 0.40*x            */
		m.b = -0.40;
		break;
	case BACKDROP_MIRROR_X: /* mirror about x = 180       */
		m.a = -1.0;
		m.e = 360.0;
		break;
	case BACKDROP_MIRROR_Y: /* mirror about y = 180       */
		m.d = -1.0;
		m.f = 360.0;
		break;
	default:
		break;
	}
	return m;
}

typedef struct {
	double lx, ly, grad_len;
	double inr, outr;
	int radial;
} LampField;

static PM field_band(double px, double py, void* user)
{
	LampField* f = (LampField*)user;
	double w = linear_weight(px, py, f->lx, f->ly, f->lx + f->grad_len, f->ly);
	return pm_mix(pm_of(warm_in()), pm_of(warm_out()), w);
}

static PM field_halo(double px, double py, void* user)
{
	LampField* f = (LampField*)user;
	double w = radial_weight(px, py, f->lx, f->ly, f->inr, f->outr);
	return pm_mix(pm_of(halo_in()), pm_of(halo_out()), w);
}

/* Hangs the brush on the lamp, then applies the backdrop transform and draws
 * the stage panel in stage coordinates. */
static void draw_field_on_backdrop(NVGcontext* vg, const Aff* backdrop,
								   NVGpaint brush, double lx, double ly)
{
	float t[6];

	nvgSave(vg);
	nvgTranslate(vg, (float)lx, (float)ly);  /* position the lamp   */
	nvgFillPaint(vg, brush);                   /* hang the brush      */
	nvgResetTransform(vg);                     /* back to stage coords */
	aff_give_nvg(backdrop, t);
	nvgTransform(vg, t[0], t[1], t[2], t[3], t[4], t[5]);
	nvgBeginPath(vg);
	nvgRect(vg, (float)PANEL_X0, (float)PANEL_Y0,
			(float)(PANEL_X1 - PANEL_X0), (float)(PANEL_Y1 - PANEL_Y0));
	nvgFill(vg);
	nvgRestore(vg);
}

typedef struct {
	const Aff* backdrop;
	NVGpaint brush;
	double lx, ly;
} BackdropDraw;

static void draw_backdrop_field(NVGcontext* vg, void* user)
{
	BackdropDraw* d = (BackdropDraw*)user;
	draw_field_on_backdrop(vg, d->backdrop, d->brush, d->lx, d->ly);
}

static void test_iso_lines_follow_lamps(NVGTTest* t)
{
	const double BAND_LX = 200.0, BAND_LY = 180.0, BAND_LEN = 200.0;
	const double HALO_CX = 320.0, HALO_CY = 240.0;
	const double HALO_INR = 10.0, HALO_OUTR = 120.0;
	const BackdropXform xforms[] = {
		BACKDROP_IDENTITY, BACKDROP_SKEW_X, BACKDROP_SKEW_Y,
		BACKDROP_MIRROR_X, BACKDROP_MIRROR_Y
	};
	NVGcontext* vg = nvgt_create(CANVAS_W, CANVAS_H);
	int k;

	if (vg == NULL) {
		t->checks++;
		nvgt_fail(t, __FILE__, __LINE__, "could not create NanoVG GL3 context");
		return;
	}

	for (k = 0; k < (int)(sizeof(xforms) / sizeof(xforms[0])); k++) {
		Aff backdrop = backdrop_matrix(xforms[k]);
		NVGTImage img;
		BackdropDraw d;
		LampField lf;
		char label[96];
		int lit = 0;

		/* The backdrop transform must genuinely move the lit geometry. */
		if (xforms[k] != BACKDROP_IDENTITY) {
			Aff id = aff_identity();
			t->checks++;
			if (panel_membership_difference(&backdrop, &id) == 0)
				nvgt_fail(t, __FILE__, __LINE__,
						  "%s did not change the lit silhouette", backdrop_name(xforms[k]));
		}

		/* --- Linear band: iso-colour lines are perpendicular to the axis the
		 * brush was hung on, i.e. vertical lines at the lamp's x.  They must
		 * stay there no matter how the backdrop is sheared or mirrored. --- */
		memset(&d, 0, sizeof(d));
		d.backdrop = &backdrop;
		d.brush = nvgLinearGradient(vg, 0.0f, 0.0f, (float)BAND_LEN, 0.0f,
									warm_in(), warm_out());
		d.lx = BAND_LX;
		d.ly = BAND_LY;
		nvgt_render(vg, draw_backdrop_field, &d, &img);

		memset(&lf, 0, sizeof(lf));
		lf.lx = BAND_LX; lf.ly = BAND_LY; lf.grad_len = BAND_LEN;
		snprintf(label, sizeof(label), "linear band over %s backdrop", backdrop_name(xforms[k]));
		check_panel_frame(t, &img, &backdrop, field_band, &lf, label, &lit);

		t->checks++;
		if (lit < 30)
			nvgt_fail(t, __FILE__, __LINE__,
					  "%s: only %d visible band samples; scene is empty",
					  backdrop_name(xforms[k]), lit);
		nvgt_image_free(&img);

		/* --- Radial halo: iso-colour lines are circles about the lamp.  They
		 * must stay circular and centred on the lamp, not follow the shear or
		 * mirror of the backdrop. --- */
		memset(&d, 0, sizeof(d));
		d.backdrop = &backdrop;
		d.brush = nvgRadialGradient(vg, 0.0f, 0.0f, (float)HALO_INR, (float)HALO_OUTR,
									halo_in(), halo_out());
		d.lx = HALO_CX;
		d.ly = HALO_CY;
		nvgt_render(vg, draw_backdrop_field, &d, &img);

		memset(&lf, 0, sizeof(lf));
		lf.lx = HALO_CX; lf.ly = HALO_CY;
		lf.inr = HALO_INR; lf.outr = HALO_OUTR; lf.radial = 1;
		snprintf(label, sizeof(label), "radial halo over %s backdrop", backdrop_name(xforms[k]));
		check_panel_frame(t, &img, &backdrop, field_halo, &lf, label, &lit);

		t->checks++;
		if (lit < 30)
			nvgt_fail(t, __FILE__, __LINE__,
					  "%s: only %d visible halo samples; scene is empty",
					  backdrop_name(xforms[k]), lit);
		nvgt_image_free(&img);
	}

	nvgt_destroy(vg);
}

/* ================================================================== */
/* Test 3: overlap colours from weights, premultiplied colours, order  */
/* ================================================================== */

typedef struct {
	NVGpaint beam_a;
	NVGpaint beam_b;
	double ax, ay, bx, by;
	int a_first;
} OverlapDraw;

/* Beam A covers x in [A_X0,A_X1], beam B covers x in [B_X0,B_X1]; both span
 * the full height.  Samples are taken away from the vertical edges. */
#define BEAM_A_X0 (-100.0)
#define BEAM_A_X1 (400.0)
#define BEAM_B_X0 (240.0)
#define BEAM_B_X1 (740.0)

static void draw_beam_rect(NVGcontext* vg, double x0, double x1)
{
	nvgBeginPath(vg);
	nvgRect(vg, (float)x0, -100.0f, (float)(x1 - x0), (float)(CANVAS_H + 200));
	nvgFill(vg);
}

static void hang_beam(NVGcontext* vg, NVGpaint paint, double lx, double ly,
					  double x0, double x1)
{
	nvgSave(vg);
	nvgTranslate(vg, (float)lx, (float)ly);
	nvgFillPaint(vg, paint);
	nvgResetTransform(vg);
	draw_beam_rect(vg, x0, x1);
	nvgRestore(vg);
}

static void draw_overlap(NVGcontext* vg, void* user)
{
	OverlapDraw* d = (OverlapDraw*)user;

	/* The translucent stage: a solid scrim over the whole frame. */
	nvgBeginPath(vg);
	nvgRect(vg, -100.0f, -100.0f, (float)(CANVAS_W + 200), (float)(CANVAS_H + 200));
	nvgFillColor(vg, nvgRGBAf(0.12f, 0.18f, 0.28f, 0.55f));
	nvgFill(vg);

	if (d->a_first) {
		hang_beam(vg, d->beam_a, d->ax, d->ay, BEAM_A_X0, BEAM_A_X1);
		hang_beam(vg, d->beam_b, d->bx, d->by, BEAM_B_X0, BEAM_B_X1);
	} else {
		hang_beam(vg, d->beam_b, d->bx, d->by, BEAM_B_X0, BEAM_B_X1);
		hang_beam(vg, d->beam_a, d->ax, d->ay, BEAM_A_X0, BEAM_A_X1);
	}
}

static void test_overlap_compositing(NVGTTest* t)
{
	const double L = 220.0;
	const double AX = 140.0, AY = 240.0;
	const double BX = 400.0, BY = 240.0;
	const NVGcolor scrim = { { { 0.12f, 0.18f, 0.28f, 0.55f } } };
	const int probes[][2] = {
		{ 0, 60 }, { 120, 240 }, { 235, 400 },    /* only A   */
		{ 260, 120 }, { 330, 360 }, { 390, 240 }, /* overlap  */
		{ 430, 80 }, { 550, 300 }, { 630, 400 }   /* only B   */
	};
	NVGcontext* vg = nvgt_create(CANVAS_W, CANVAS_H);
	OverlapDraw d;
	NVGTImage img_first, img_second;
	PM backdrop;
	int i;
	int saw_overlap_difference = 0;

	if (vg == NULL) {
		t->checks++;
		nvgt_fail(t, __FILE__, __LINE__, "could not create NanoVG GL3 context");
		return;
	}

	memset(&d, 0, sizeof(d));
	d.beam_a = nvgLinearGradient(vg, 0.0f, 0.0f, (float)L, 0.0f, warm_in(), cool_out());
	d.beam_b = nvgLinearGradient(vg, 0.0f, 0.0f, (float)L, 0.0f, cool_in(), cool_out());
	d.ax = AX; d.ay = AY; d.bx = BX; d.by = BY;

	backdrop = pm_of(scrim);

	/* A then B. */
	d.a_first = 1;
	nvgt_render(vg, draw_overlap, &d, &img_first);

	/* B then A. */
	d.a_first = 0;
	nvgt_render(vg, draw_overlap, &d, &img_second);

	for (i = 0; i < (int)(sizeof(probes) / sizeof(probes[0])); i++) {
		int x = probes[i][0], y = probes[i][1];
		double ta = linear_weight((double)x, (double)y, AX, AY, AX + L, AY);
		double tb = linear_weight((double)x, (double)y, BX, BY, BX + L, BY);
		PM a = pm_mix(pm_of(warm_in()), pm_of(cool_out()), ta);
		PM b = pm_mix(pm_of(cool_in()), pm_of(cool_out()), tb);
		int in_a = ((double)x >= BEAM_A_X0 && (double)x <= BEAM_A_X1);
		int in_b = ((double)x >= BEAM_B_X0 && (double)x <= BEAM_B_X1);
		PM e_first = backdrop;
		PM e_second = backdrop;

		if (in_a) e_first = pm_over(a, e_first);
		if (in_b) e_first = pm_over(b, e_first);

		if (in_b) e_second = pm_over(b, e_second);
		if (in_a) e_second = pm_over(a, e_second);

		check_pm(t, &img_first, x, y, e_first, TOL, "overlap A-then-B");
		check_pm(t, &img_second, x, y, e_second, TOL, "overlap B-then-A");

		if (in_a && in_b) {
			float p1[4], p2[4];
			nvgt_color_at(&img_first, x, y, p1);
			nvgt_color_at(&img_second, x, y, p2);
			if (fabs(p1[0] - p2[0]) > 0.01 || fabs(p1[1] - p2[1]) > 0.01 ||
				fabs(p1[2] - p2[2]) > 0.01 || fabs(p1[3] - p2[3]) > 0.01)
				saw_overlap_difference = 1;
		}
	}

	/* With translucent beams the draw order must matter; if it did not, the
	 * order-sensitive expectation above would be vacuous. */
	t->checks++;
	if (!saw_overlap_difference)
		nvgt_fail(t, __FILE__, __LINE__,
				  "overlap colour did not change with layer draw order");

	nvgt_image_free(&img_first);
	nvgt_image_free(&img_second);
	nvgt_destroy(vg);
}

/* ================================================================== */
/* Test 4: dimming a lamp later keeps earlier spots at full brightness */
/* ================================================================== */

static void draw_one_band(NVGcontext* vg, NVGpaint brush, double lx, double ly,
						  double x0, double x1, double alpha)
{
	nvgSave(vg);
	nvgGlobalAlpha(vg, (float)alpha);
	nvgTranslate(vg, (float)lx, (float)ly);
	nvgFillPaint(vg, brush);
	nvgResetTransform(vg);
	nvgBeginPath(vg);
	nvgRect(vg, (float)x0, -100.0f, (float)(x1 - x0), (float)(CANVAS_H + 200));
	nvgFill(vg);
	nvgRestore(vg);
}

/* Draws the same brush but with both endpoint alphas multiplied by dim. */
static NVGpaint dimmed_copy(NVGpaint p, float dim)
{
	p.innerColor.a *= dim;
	p.outerColor.a *= dim;
	return p;
}

static void test_dimming_keeps_earlier_spots(NVGTTest* t)
{
	const double L = 160.0;
	const double AX = 90.0, AY = 240.0;
	const double BX = 470.0, BY = 240.0;
	const int a_probe[2] = { 150, 200 };
	const int a_probe2[2] = { 220, 320 };
	const int b_probe[2] = { 520, 260 };
	const double DIM = 0.25;
	NVGcontext* vg = nvgt_create(CANVAS_W, CANVAS_H);
	NVGpaint brush;
	NVGTImage ref, dim;
	PM expected;
	float a_ref[4], a_ref2[4], a_after[4], a_after2[4];
	int i;

	if (vg == NULL) {
		t->checks++;
		nvgt_fail(t, __FILE__, __LINE__, "could not create NanoVG GL3 context");
		return;
	}

	brush = nvgLinearGradient(vg, 0.0f, 0.0f, (float)L, 0.0f, warm_in(), warm_out());

	/* Reference: lamp A at full brightness, left half only. */
	nvgt_begin(vg, CANVAS_W, CANVAS_H);
	draw_one_band(vg, brush, AX, AY, -100.0, 320.0, 1.0);
	nvgt_end(vg, &ref);
	nvgt_color_at(&ref, a_probe[0], a_probe[1], a_ref);
	nvgt_color_at(&ref, a_probe2[0], a_probe2[1], a_ref2);
	nvgt_image_free(&ref);

	/* Lamp A at full brightness, then lamp B dimmed by global alpha, drawn
	 * later in the same frame on the right half. */
	nvgt_begin(vg, CANVAS_W, CANVAS_H);
	draw_one_band(vg, brush, AX, AY, -100.0, 320.0, 1.0);
	draw_one_band(vg, brush, BX, BY, 400.0, 740.0, DIM);
	nvgt_end(vg, &dim);

	/* A's spot must be exactly what it was before B was dimmed. */
	nvgt_color_at(&dim, a_probe[0], a_probe[1], a_after);
	nvgt_color_at(&dim, a_probe2[0], a_probe2[1], a_after2);
	for (i = 0; i < 4; i++) {
		t->checks++;
		if (fabs(a_ref[i] - a_after[i]) > 0.006)
			nvgt_fail(t, __FILE__, __LINE__,
					  "lamp A pixel changed after dimming B (channel %d): %.4f -> %.4f",
					  i, a_ref[i], a_after[i]);
		t->checks++;
		if (fabs(a_ref2[i] - a_after2[i]) > 0.006)
			nvgt_fail(t, __FILE__, __LINE__,
					  "lamp A pixel 2 changed after dimming B (channel %d): %.4f -> %.4f",
					  i, a_ref2[i], a_after2[i]);
	}

	/* A still has its independent full-brightness value. */
	expected = lamp_field(a_probe[0], a_probe[1], AX, AY, L, warm_in(), warm_out());
	check_pm(t, &dim, a_probe[0], a_probe[1], expected, TOL, "lamp A full brightness retained");
	expected = lamp_field(a_probe2[0], a_probe2[1], AX, AY, L, warm_in(), warm_out());
	check_pm(t, &dim, a_probe2[0], a_probe2[1], expected, TOL, "lamp A full brightness retained (2)");

	/* The dimmed lamp B must really be dimmed: its premultiplied colour is
	 * the full value scaled by DIM (global alpha scales alpha before the
	 * shader premultiplies). */
	expected = lamp_field(b_probe[0], b_probe[1], BX, BY, L, warm_in(), warm_out());
	expected = pm_scale(expected, DIM);
	check_pm(t, &dim, b_probe[0], b_probe[1], expected, TOL, "dimmed lamp B brightness");

	/* Non-vacuity: the full-brightness value at B's probe differs from the
	 * dimmed one by a wide margin. */
	t->checks++;
	if (expected.a < 0.02)
		nvgt_fail(t, __FILE__, __LINE__,
				  "dimmed lamp B is nearly transparent; dimming check is vacuous");
	nvgt_image_free(&dim);

	/* Variant: dim by using a dimmed copy of the brush for B after A was
	 * drawn.  The already-recorded lamp A draw keeps its own copy. */
	nvgt_begin(vg, CANVAS_W, CANVAS_H);
	draw_one_band(vg, brush, AX, AY, -100.0, 320.0, 1.0);
	nvgt_end(vg, &ref);
	nvgt_color_at(&ref, a_probe[0], a_probe[1], a_ref);
	nvgt_image_free(&ref);

	nvgt_begin(vg, CANVAS_W, CANVAS_H);
	draw_one_band(vg, brush, AX, AY, -100.0, 320.0, 1.0);
	draw_one_band(vg, dimmed_copy(brush, (float)DIM), BX, BY, 400.0, 740.0, 1.0);
	nvgt_end(vg, &dim);
	nvgt_color_at(&dim, a_probe[0], a_probe[1], a_after);
	for (i = 0; i < 4; i++) {
		t->checks++;
		if (fabs(a_ref[i] - a_after[i]) > 0.006)
			nvgt_fail(t, __FILE__, __LINE__,
					  "lamp A pixel changed after dimming B's brush copy (channel %d): %.4f -> %.4f",
					  i, a_ref[i], a_after[i]);
	}
	expected = pm_scale(lamp_field(b_probe[0], b_probe[1], BX, BY, L, warm_in(), warm_out()), DIM);
	check_pm(t, &dim, b_probe[0], b_probe[1], expected, TOL, "dimmed brush copy for lamp B");

	nvgt_image_free(&dim);
	nvgt_destroy(vg);
}

/* ------------------------------------------------------------------ */
/* Runner                                                              */
/* ------------------------------------------------------------------ */

typedef void (*TestFn)(NVGTTest*);

int main(void)
{
	static const struct {
		const char* name;
		TestFn fn;
	} tests[] = {
		{ "one brush bound to two lamps, stage moved afterwards", test_same_brush_two_lamps },
		{ "iso-colour lines follow lamps through shear and mirror", test_iso_lines_follow_lamps },
		{ "overlap from weights, premultiplied stops, draw order", test_overlap_compositing },
		{ "dimming a lamp keeps earlier spots bright", test_dimming_keeps_earlier_spots },
	};
	int i;
	int failed_tests = 0;

	for (i = 0; i < (int)(sizeof(tests) / sizeof(tests[0])); i++) {
		NVGTTest t;
		memset(&t, 0, sizeof(t));
		t.name = tests[i].name;
		t.max_report = 25;

		tests[i].fn(&t);

		if (t.failures == 0)
			printf("PASS  %s (%d checks)\n", t.name, t.checks);
		else {
			printf("FAIL  %s (%d/%d checks failed)\n", t.name, t.checks_failed, t.checks);
			failed_tests++;
		}
	}

	if (failed_tests == 0) {
		printf("All %d integration tests passed.\n", (int)(sizeof(tests) / sizeof(tests[0])));
		return 0;
	}
	printf("%d of %d integration tests failed.\n", failed_tests, (int)(sizeof(tests) / sizeof(tests[0])));
	return 1;
}
