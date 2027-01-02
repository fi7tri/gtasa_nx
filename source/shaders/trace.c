/* trace.c -- record how a few frames are drawn, to find where the 3D scene ends */
#include <GLES3/gl3.h>
#include <stdio.h>
#include "../config.h"
#include "trace.h"

static FILE *out;
static unsigned frame, captures, draws, verts;
static int last = -1; /* depth test/write + blend state of the previous draw */

static void flush(void) {
  if (draws)
    fprintf(out, "  %u draws, %u verts, depthtest=%d depthwrite=%d blend=%d\n",
            draws, verts, last & 1, (last >> 1) & 1, (last >> 2) & 1);
  draws = verts = 0;
}

static void draw(GLsizei count) {
  GLboolean write;
  if (!out)
    return;
  glGetBooleanv(GL_DEPTH_WRITEMASK, &write);
  int s = glIsEnabled(GL_DEPTH_TEST) | (write << 1) | (glIsEnabled(GL_BLEND) << 2);
  if (s != last) {
    flush();
    last = s;
  }
  draws++;
  verts += count;
}

static void target(const char *what) {
  GLint fb = 0, type = 0, depth = 0, vp[4];
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fb);
  glGetIntegerv(GL_VIEWPORT, vp);
  GLenum att = fb ? GL_DEPTH_ATTACHMENT : GL_DEPTH;
  glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, att,
      GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &type);
  if (type != GL_NONE)
    glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, att,
        GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE, &depth);
  fprintf(out, "%s fb=%d depthtype=0x%x bits=%d viewport=%dx%d\n",
          what, fb, type, depth, vp[2], vp[3]);
}

void trace_BindFramebuffer(GLenum t, GLuint fb) {
  if (out) flush();
  glBindFramebuffer(t, fb);
  if (out) target("bind");
}

void trace_Clear(GLbitfield mask) {
  if (out) {
    flush();
    fprintf(out, "clear%s%s%s\n", mask & GL_COLOR_BUFFER_BIT ? " color" : "",
            mask & GL_DEPTH_BUFFER_BIT ? " depth" : "",
            mask & GL_STENCIL_BUFFER_BIT ? " stencil" : "");
    target("  on");
  }
  glClear(mask);
}

void trace_DrawArrays(GLenum mode, GLint first, GLsizei count) {
  draw(count);
  glDrawArrays(mode, first, count);
}

void trace_DrawElements(GLenum mode, GLsizei count, GLenum type, const void *idx) {
  draw(count);
  glDrawElements(mode, count, type, idx);
}

void trace_frame(void) {
  if (out) { /* the traced frame just ended */
    flush();
    fclose(out);
    out = 0;
  }
  if (config.light_debug != 2 || ++frame % 600 || captures >= 5)
    return;
  out = fopen("gltrace.log", captures++ ? "a" : "w");
  if (out) {
    fprintf(out, "=== frame %u\n", frame);
    last = -1;
    draws = verts = 0;
    target("start");
  }
}
