/* bloom.c -- quarter-resolution bloom applied just before the game's swap */
#include <GLES2/gl2.h>
#include "bloom.h"

/* level: 1 low, 2 medium, 3 high, 4 test. {threshold, strength} */
static const float PRESET[4][2] = {
  {0.70f, 1.0f}, {0.60f, 1.6f}, {0.50f, 2.4f}, {0.30f, 3.0f}};
#define VAO_BINDING 0x85B5

static const char *VS =
  "attribute vec2 p; varying vec2 uv;"
  "void main(){uv=p*0.5+0.5;gl_Position=vec4(p,0.0,1.0);}";
static const char *FS =
  "precision mediump float; varying vec2 uv;"
  "uniform sampler2D t; uniform vec2 d; uniform int m;"
  "uniform float th; uniform float k;"
  "vec3 s(float x,float y){return texture2D(t,uv+d*vec2(x,y)).rgb;}"
  "void main(){vec3 c;"
  "if(m==0){c=(s(-1.,-1.)+s(1.,-1.)+s(-1.,1.)+s(1.,1.))*0.25;"
  "float l=max(c.r,max(c.g,c.b));"
  "c*=max(l-th,0.0)/(1.0-th);}"
  "else if(m==1){c=texture2D(t,uv).rgb*0.227;"
  "c+=(s(1.385,1.385)+s(-1.385,-1.385))*0.316;"
  "c+=(s(3.231,3.231)+s(-3.231,-3.231))*0.070;}"
  "else c=texture2D(t,uv).rgb*k;"
  "gl_FragColor=vec4(c,1.0);}";

static GLuint prog, tex[3], fbo[2];
static GLint ud, um, uth, uk;
static GLint linked;
static int W, H;

static GLuint compile(GLenum type, const char *src) {
  GLuint s = glCreateShader(type);
  glShaderSource(s, 1, &src, 0);
  glCompileShader(s);
  return s;
}

static void setup(int w, int h) {
  if (!prog) {
    prog = glCreateProgram();
    glAttachShader(prog, compile(GL_VERTEX_SHADER, VS));
    glAttachShader(prog, compile(GL_FRAGMENT_SHADER, FS));
    glBindAttribLocation(prog, 0, "p");
    glLinkProgram(prog);
    ud = glGetUniformLocation(prog, "d");
    um = glGetUniformLocation(prog, "m");
    uth = glGetUniformLocation(prog, "th");
    uk = glGetUniformLocation(prog, "k");
    glGetProgramiv(prog, GL_LINK_STATUS, &linked);
    glGenTextures(3, tex);
    glGenFramebuffers(2, fbo);
  }
  W = w; H = h;
  for (int i = 0; i < 3; i++) {
    int tw = i == 2 ? w : w / 4, th = i == 2 ? h : h / 4;
    glBindTexture(GL_TEXTURE_2D, tex[i]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, tw, th, 0, GL_RGB, GL_UNSIGNED_BYTE, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    if (i < 2) {
      glBindFramebuffer(GL_FRAMEBUFFER, fbo[i]);
      glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex[i], 0);
    }
  }
}

static void pass(GLuint dst, GLuint src, int mode, float dx, float dy, int w, int h) {
  glBindFramebuffer(GL_FRAMEBUFFER, dst);
  glViewport(0, 0, w, h);
  glBindTexture(GL_TEXTURE_2D, src);
  glUniform1i(um, mode);
  glUniform2f(ud, dx, dy);
  glDrawArrays(GL_TRIANGLES, 0, 3);
}

/* corner square for test mode: green = running, magenta = shader failed */
static void marker(int h) {
  GLfloat cc[4];
  GLint box[4];
  glGetFloatv(GL_COLOR_CLEAR_VALUE, cc);
  glGetIntegerv(GL_SCISSOR_BOX, box);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glEnable(GL_SCISSOR_TEST);
  glScissor(8, h - 40, 32, 32);
  glClearColor(linked ? 0 : 1, linked ? 1 : 0, linked ? 0 : 1, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  glDisable(GL_SCISSOR_TEST);
  glScissor(box[0], box[1], box[2], box[3]);
  glClearColor(cc[0], cc[1], cc[2], cc[3]);
}

void bloom_apply(EGLDisplay dpy, EGLSurface surf, int level) {
  static const GLfloat tri[] = {-1, -1, 3, -1, -1, 3};
  static const GLenum caps[] = {GL_BLEND, GL_DEPTH_TEST, GL_SCISSOR_TEST,
                                GL_CULL_FACE, GL_STENCIL_TEST};
  static void (*bind_vao)(GLuint);
  static void (*bind_sampler)(GLuint, GLuint);
  GLint smp = 0;
  GLboolean on[5], mask[4];
  GLint op, ob, oa, ot, of, vp[4], bf[4], vao = 0;
  GLint ae, as, ast, aty, an, ab;
  EGLint w = 0, h = 0;
  void *ap;

  eglQuerySurface(dpy, surf, EGL_WIDTH, &w);
  eglQuerySurface(dpy, surf, EGL_HEIGHT, &h);
  if (w < 4 || h < 4 || level < 1) return;
  if (level > 4) level = 4;

  /* save the game's GL state */
  if (!bind_vao)
    bind_vao = (void (*)(GLuint))eglGetProcAddress("glBindVertexArray");
  if (bind_vao) {
    glGetIntegerv(VAO_BINDING, &vao);
    bind_vao(0);
  }
  glGetIntegerv(GL_CURRENT_PROGRAM, &op);
  glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &ob);
  glGetIntegerv(GL_ACTIVE_TEXTURE, &oa);
  glActiveTexture(GL_TEXTURE0);
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &ot);
  /* a game sampler left on unit 0 would override our texture filtering */
  if (!bind_sampler)
    bind_sampler = (void (*)(GLuint, GLuint))eglGetProcAddress("glBindSampler");
  if (bind_sampler) {
    glGetIntegerv(0x8919 /* GL_SAMPLER_BINDING */, &smp);
    bind_sampler(0, 0);
  }
  glGetIntegerv(GL_FRAMEBUFFER_BINDING, &of);
  glGetIntegerv(GL_VIEWPORT, vp);
  glGetIntegerv(GL_BLEND_SRC_RGB, &bf[0]);
  glGetIntegerv(GL_BLEND_DST_RGB, &bf[1]);
  glGetIntegerv(GL_BLEND_SRC_ALPHA, &bf[2]);
  glGetIntegerv(GL_BLEND_DST_ALPHA, &bf[3]);
  glGetBooleanv(GL_COLOR_WRITEMASK, mask);
  glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &ae);
  glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_SIZE, &as);
  glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &ast);
  glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_TYPE, &aty);
  glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &an);
  glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &ab);
  glGetVertexAttribPointerv(0, GL_VERTEX_ATTRIB_ARRAY_POINTER, &ap);
  for (int i = 0; i < 5; i++) {
    on[i] = glIsEnabled(caps[i]);
    glDisable(caps[i]);
  }
  glColorMask(1, 1, 1, 1);

  if (w != W || h != H) setup(w, h);

  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glBindTexture(GL_TEXTURE_2D, tex[2]);
  glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, w, h);

  glUseProgram(prog);
  glUniform1f(uth, PRESET[level - 1][0]);
  glUniform1f(uk, PRESET[level - 1][1]);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, tri);

  int qw = w / 4, qh = h / 4;
  pass(fbo[0], tex[2], 0, 1.0f / w, 1.0f / h, qw, qh);
  pass(fbo[1], tex[0], 1, 1.0f / qw, 0, qw, qh);
  pass(fbo[0], tex[1], 1, 0, 1.0f / qh, qw, qh);
  pass(fbo[1], tex[0], 1, 2.0f / qw, 0, qw, qh); /* second, wider blur */
  pass(fbo[0], tex[1], 1, 0, 2.0f / qh, qw, qh);
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE);
  pass(0, tex[0], 2, 0, 0, w, h);

  if (level == 4) marker(h);

  /* restore */
  glBindBuffer(GL_ARRAY_BUFFER, ab);
  glVertexAttribPointer(0, as, aty, an, ast, ap);
  if (!ae) glDisableVertexAttribArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, ob);
  glUseProgram(op);
  glBindTexture(GL_TEXTURE_2D, ot);
  if (bind_sampler) bind_sampler(0, smp);
  glActiveTexture(oa);
  glBindFramebuffer(GL_FRAMEBUFFER, of);
  glViewport(vp[0], vp[1], vp[2], vp[3]);
  glBlendFuncSeparate(bf[0], bf[1], bf[2], bf[3]);
  glColorMask(mask[0], mask[1], mask[2], mask[3]);
  for (int i = 0; i < 5; i++)
    (on[i] ? glEnable : glDisable)(caps[i]);
  if (bind_vao) bind_vao(vao);
}
