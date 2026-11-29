/*
 * Off-screen OpenGL context used by the NanoVG integration tests.
 *
 * The tests need a real GL 3.2+ core context with a stencil buffer, but they do
 * not need a window or a display: everything is rendered into an off-screen
 * framebuffer and read back with glReadPixels().
 *
 * The context creation is platform specific:
 *   - macOS uses CGL (the only reliably available headless GL on stock macOS).
 *   - other platforms can use GLEW/GLEXT style headers; a context creation
 *     backend for them is intentionally not provided here (see nvgt_gl.c).
 *
 * Include order matters: nvg_gl.h pulls in the GL headers, so include this
 * header before "nanovg_gl.h".
 */
#ifndef NVGT_GL_H
#define NVGT_GL_H

#ifdef __cplusplus
extern "C" {
#endif

#if defined(__APPLE__)
#  ifndef GL_SILENCE_DEPRECATION
#    define GL_SILENCE_DEPRECATION 1
#  endif
#  include <OpenGL/gl3.h>
#  include <OpenGL/OpenGL.h>
#elif defined(NVGT_GL_USE_GLEW)
#  include <GL/glew.h>
#elif defined(NVGT_GL_USE_GLES3)
#  include <GLES3/gl3.h>
#else
#  include <GL/gl.h>
#  include <GL/glext.h>
#endif

/* Creates an invisible GL 3.2-core context and an RGBA8 + depth24/stencil8
 * framebuffer of the given size.  Returns 1 on success, 0 on failure (details
 * are printed on stderr). */
int nvgt_gl_create_offscreen(int width, int height);

/* Binds the off-screen framebuffer and sets the viewport.  Call before
 * nvgBeginFrame(). */
void nvgt_gl_bind_framebuffer(void);

/* Clears the off-screen framebuffer to transparent black (color, depth and
 * stencil). */
void nvgt_gl_clear(void);

/* Reads the framebuffer back as tightly packed RGBA8, top-down in NanoVG's
 * coordinate system (row 0 is y=0).  Returns 1 on success. */
int nvgt_gl_read_rgba(unsigned char* rgba);

int nvgt_gl_width(void);
int nvgt_gl_height(void);

/* Releases the framebuffer, texture, renderbuffer and the GL context. */
void nvgt_gl_destroy_offscreen(void);

#ifdef __cplusplus
}
#endif

#endif /* NVGT_GL_H */
