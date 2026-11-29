/*
 * Off-screen OpenGL context used by the NanoVG integration tests.
 * See nvgt_gl.h for the contract.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nvgt_gl.h"

#if defined(__APPLE__)

static CGLContextObj g_ctx = NULL;
static CGLPixelFormatObj g_pix = NULL;
static GLuint g_fbo = 0;
static GLuint g_tex = 0;
static GLuint g_rbo = 0;
static int g_w = 0;
static int g_h = 0;

static void print_cgl_error(const char* what, CGLError err)
{
	fprintf(stderr, "nvgt_gl: %s failed (CGLError %d: %s)\n", what, (int)err, CGLErrorString(err));
}

int nvgt_gl_create_offscreen(int width, int height)
{
	CGLPixelFormatAttribute attrs[] = {
		kCGLPFAOpenGLProfile, (CGLPixelFormatAttribute)kCGLOGLPVersion_3_2_Core,
		kCGLPFAColorSize, (CGLPixelFormatAttribute)24,
		kCGLPFAAlphaSize, (CGLPixelFormatAttribute)8,
		kCGLPFADepthSize, (CGLPixelFormatAttribute)24,
		kCGLPFAStencilSize, (CGLPixelFormatAttribute)8,
		kCGLPFASampleBuffers, (CGLPixelFormatAttribute)0,
		(CGLPixelFormatAttribute)0
	};
	GLint npix = 0;
	CGLError err;
	const char* ver;

	if (width <= 0 || height <= 0)
		return 0;

	err = CGLChoosePixelFormat(attrs, &g_pix, &npix);
	if (err != kCGLNoError || g_pix == NULL) {
		print_cgl_error("CGLChoosePixelFormat", err);
		return 0;
	}

	err = CGLCreateContext(g_pix, NULL, &g_ctx);
	if (err != kCGLNoError || g_ctx == NULL) {
		print_cgl_error("CGLCreateContext", err);
		return 0;
	}

	CGLSetCurrentContext(g_ctx);

	ver = (const char*)glGetString(GL_VERSION);
	if (ver == NULL) {
		fprintf(stderr, "nvgt_gl: no GL context became current\n");
		return 0;
	}

	g_w = width;
	g_h = height;

	glGenTextures(1, &g_tex);
	glBindTexture(GL_TEXTURE_2D, g_tex);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, g_w, g_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

	glGenRenderbuffers(1, &g_rbo);
	glBindRenderbuffer(GL_RENDERBUFFER, g_rbo);
	glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, g_w, g_h);

	glGenFramebuffers(1, &g_fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_tex, 0);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, g_rbo);

	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
		fprintf(stderr, "nvgt_gl: off-screen framebuffer is incomplete\n");
		return 0;
	}

	glViewport(0, 0, g_w, g_h);
	if (glGetError() != GL_NO_ERROR) {
		fprintf(stderr, "nvgt_gl: GL error while creating the off-screen target\n");
		return 0;
	}

	return 1;
}

void nvgt_gl_bind_framebuffer(void)
{
	glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
	glViewport(0, 0, g_w, g_h);
}

void nvgt_gl_clear(void)
{
	glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
	glViewport(0, 0, g_w, g_h);
	glDisable(GL_SCISSOR_TEST);
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	glStencilMask(0xff);
	glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
	glClearStencil(0);
	glClearDepth(1.0);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
}

int nvgt_gl_read_rgba(unsigned char* rgba)
{
	unsigned char* bottom_up;
	int y;

	if (rgba == NULL || g_fbo == 0)
		return 0;

	bottom_up = (unsigned char*)malloc((size_t)g_w * (size_t)g_h * 4u);
	if (bottom_up == NULL)
		return 0;

	glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
	glPixelStorei(GL_PACK_ALIGNMENT, 1);
	glReadBuffer(GL_COLOR_ATTACHMENT0);
	glReadPixels(0, 0, g_w, g_h, GL_RGBA, GL_UNSIGNED_BYTE, bottom_up);

	if (glGetError() != GL_NO_ERROR) {
		free(bottom_up);
		return 0;
	}

	/* GL stores rows bottom-up; NanoVG addresses y downward from the top. */
	for (y = 0; y < g_h; y++) {
		memcpy(rgba + (size_t)y * (size_t)g_w * 4u,
			   bottom_up + (size_t)(g_h - 1 - y) * (size_t)g_w * 4u,
			   (size_t)g_w * 4u);
	}

	free(bottom_up);
	return 1;
}

int nvgt_gl_width(void)
{
	return g_w;
}

int nvgt_gl_height(void)
{
	return g_h;
}

void nvgt_gl_destroy_offscreen(void)
{
	if (g_ctx != NULL) {
		CGLSetCurrentContext(g_ctx);
		if (g_fbo != 0) {
			glDeleteFramebuffers(1, &g_fbo);
			g_fbo = 0;
		}
		if (g_rbo != 0) {
			glDeleteRenderbuffers(1, &g_rbo);
			g_rbo = 0;
		}
		if (g_tex != 0) {
			glDeleteTextures(1, &g_tex);
			g_tex = 0;
		}
		CGLSetCurrentContext(NULL);
		CGLDestroyContext(g_ctx);
		g_ctx = NULL;
	}
	if (g_pix != NULL) {
		CGLDestroyPixelFormat(g_pix);
		g_pix = NULL;
	}
	g_w = g_h = 0;
}

#else /* !__APPLE__ */

/*
 * Headless context creation is only implemented for macOS in this test suite.
 * On other platforms, link the tests against the platform's windowing/GL setup
 * and provide these functions yourself (GLFW with a hidden window works).
 */
int nvgt_gl_create_offscreen(int width, int height)
{
	(void)width;
	(void)height;
	fprintf(stderr, "nvgt_gl: off-screen GL context creation is not implemented on this platform\n");
	return 0;
}

void nvgt_gl_bind_framebuffer(void) {}
void nvgt_gl_clear(void) {}
int nvgt_gl_read_rgba(unsigned char* rgba) { (void)rgba; return 0; }
int nvgt_gl_width(void) { return 0; }
int nvgt_gl_height(void) { return 0; }
void nvgt_gl_destroy_offscreen(void) {}

#endif /* __APPLE__ */
