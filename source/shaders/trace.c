/* trace.c -- watch the game's GL calls to find where the 3D scene is finished */
#include <GLES3/gl3.h>
#include "../config.h"
#include "bloom.h"
#include "lights.h"
#include "shadows.h"
#include "trace.h"

static GLint scene_fb; /* offscreen buffer with 24-bit depth last cleared */
static unsigned draws;
static int done;

static int scene_bound(void) {
  GLint fb = 0;
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fb);
  return fb == scene_fb;
}

void trace_Clear(GLbitfield mask) {
  glClear(mask);
  if (!(mask & GL_DEPTH_BUFFER_BIT))
    return;
  GLint fb = 0, bits = 0;
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fb);
  if (!fb)
    return;
  glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
      GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE, &bits);
  if (bits == 24) { /* reflections use 16-bit buffers */
    scene_fb = fb;
    draws = 0;
  }
}

void trace_BindFramebuffer(GLenum target, GLuint next) {
  GLint cur = 0;
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &cur);
  /* leaving the scene buffer after many draws: the world is complete */
  if (!done && cur && cur == scene_fb && (GLuint)cur != next && draws > 30) {
    done = 1;
    shadows_apply(cur);
    if (config.bloom)
      bloom_apply(cur, config.bloom);
    lights_apply(cur);
  }
  glBindFramebuffer(target, next);
}

void trace_DrawArrays(GLenum mode, GLint first, GLsizei count) {
  draws++;
  glDrawArrays(mode, first, count);
  if (scene_fb && !done && scene_bound())
    shadows_cast(mode, first, count, 0, 0, 0);
}

void trace_DrawElements(GLenum mode, GLsizei count, GLenum type, const void *idx) {
  draws++;
  glDrawElements(mode, count, type, idx);
  if (scene_fb && !done && scene_bound())
    shadows_cast(mode, 0, count, type, idx, 1);
}

void trace_frame(void) {
  /* forget last frame, or its draws trigger us before the world is drawn */
  done = 0;
  scene_fb = 0;
  draws = 0;
}
