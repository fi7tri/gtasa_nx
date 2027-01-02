/* lights.c -- stage 2: depth-based point lights placed at the game's coronas */
#include <GLES3/gl3.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "../config.h"
#include "lights.h"

#define CORONAS 64
#define STRIDE 80
#define MAX_LIGHTS 32
#define POWER 1.1f        /* streetlamps and headlights */
#define SIGNAL_POWER 1.4f /* small coronas: traffic and tail lights */ /* brightness of the added light */
#define LIFT 0.08f /* share added even on very dark surfaces */

extern void static_shadow_stub(void);
__attribute__((visibility("hidden"))) uintptr_t static_shadow_page, static_shadow_cont;

static const uint8_t *coronas;
static const float *near_z, *far_z, *fov;
static bool (*to_screen)(const float *, float *, float *, float *, bool, bool);

static void *sym(so_module *m, const char *name) {
  return so_try_find_addr_rx(m, name) ? (void *)so_find_addr_rx(m, name) : 0;
}

void lights_patch(so_module *game) {
  static const char *car =
      "_ZN8CShadows19StoreCarLightShadowEP8CVehicleiP9RwTextureP7CVectorffffhhhf";
  static const char *stat =
      "_ZN8CShadows17StoreStaticShadowEyhP9RwTextureP7CVectorffffshhhfffbf";
  if (!config.light_debug)
    return;
  coronas = sym(game, "_ZN8CCoronas8aCoronasE");
  near_z = sym(game, "_ZN5CDraw13ms_fNearClipZE");
  far_z = sym(game, "_ZN5CDraw12ms_fFarClipZE");
  fov = sym(game, "_ZN5CDraw7ms_fFOVE");
  to_screen = sym(game, "_ZN7CSprite15CalcScreenCoorsERK5RwV3dPS0_PfS4_bb");
  if (config.light_debug != 1)
    return;
  if (sym(game, car))
    *(uint32_t *)so_find_addr(game, car) = 0xD65F03C0; /* RET */
  if (sym(game, stat)) {
    uintptr_t rx = so_find_addr_rx(game, stat);
    uint32_t *code = (uint32_t *)so_find_addr(game, stat);
    if (code[3] == 0xb0001288) { /* only patch the exact libGame.so */
      static_shadow_page = (rx & ~(uintptr_t)0xfff) + 0x251000;
      static_shadow_cont = rx + 16;
      hook_arm64((uintptr_t)code, (uintptr_t)static_shadow_stub);
    }
  }
}

static const char *VS =
  "#version 300 es\n"
  "void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
  "gl_Position=vec4(p*2.0-1.0,0.0,1.0);}";
static const char *FS =
  "#version 300 es\n"
  "precision highp float;"
  "uniform sampler2D dt; uniform vec2 res; uniform vec3 cam;" /* near far focal */
  "uniform vec4 lp[32]; uniform vec3 lc[32]; uniform int n; uniform int view;"
  "uniform float gain;"
  "out vec4 o;"
  "void main(){"
  "float d=texelFetch(dt,ivec2(gl_FragCoord.xy),0).r;"
  "float z=2.0*cam.x*cam.y/(cam.y+cam.x-(2.0*d-1.0)*(cam.y-cam.x));"
  "vec3 P=vec3((gl_FragCoord.xy-res*0.5)*z/cam.z,z);"
  "vec3 N=-normalize(cross(dFdx(P),dFdy(P)));"
  "if(view==1){o=vec4(vec3(fract(z/10.0)),1.0);"
  "for(int i=0;i<n;i++){" /* red dot on every light that was picked */
  "vec2 q=lp[i].xy*cam.z/lp[i].z+res*0.5;"
  "if(lp[i].z>0.5&&distance(q,gl_FragCoord.xy)<7.0)o=vec4(1.0,0.0,0.0,1.0);}"
  "return;}"
  "if(d>=0.99999||z>90.0)discard;"
  "vec3 sum=vec3(0.0);"
  "for(int i=0;i<n;i++){vec3 L=lp[i].xyz-P;float r=length(L);"
  "if(r>=lp[i].w)continue;"
  "float a=clamp(1.0-(r*r)/(lp[i].w*lp[i].w),0.0,1.0);"
  "sum+=lc[i]*a*a*max(dot(N,L/max(r,0.001))*0.8+0.2,0.0);}"
  "o=vec4(sum*gain,1.0);}";

static GLuint prog, vao, tex, fbo;
static GLint ures, ucam, ulp, ulc, un, uview, ugain, ok;
static int W, H;

static GLuint compile(GLenum type, const char *src) {
  GLuint s = glCreateShader(type);
  glShaderSource(s, 1, &src, 0);
  glCompileShader(s);
  return s;
}

static void setup(int w, int h, GLint format) {
  if (!prog) {
    prog = glCreateProgram();
    glAttachShader(prog, compile(GL_VERTEX_SHADER, VS));
    glAttachShader(prog, compile(GL_FRAGMENT_SHADER, FS));
    glLinkProgram(prog);
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    ures = glGetUniformLocation(prog, "res");
    ucam = glGetUniformLocation(prog, "cam");
    ulp = glGetUniformLocation(prog, "lp");
    ulc = glGetUniformLocation(prog, "lc");
    un = glGetUniformLocation(prog, "n");
    uview = glGetUniformLocation(prog, "view");
    ugain = glGetUniformLocation(prog, "gain");
    glGenVertexArrays(1, &vao);
    glGenFramebuffers(1, &fbo);
  } else {
    glDeleteTextures(1, &tex);
  }
  W = w; H = h;
  /* the depth copy only works with the exact same format as the scene's */
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexStorage2D(GL_TEXTURE_2D, 1, format, w, h);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER,
      format == GL_DEPTH24_STENCIL8 ? GL_DEPTH_STENCIL_ATTACHMENT
                                    : GL_DEPTH_ATTACHMENT,
      GL_TEXTURE_2D, tex, 0);
}

/* the game's projection, turned back into view space; fails behind camera */
static bool probe(const float *p, int w, int h, float focal, float *v) {
  float s[3], sw, sh;
  if (!to_screen(p, s, &sw, &sh, false, false))
    return false;
  v[0] = (s[0] - w * 0.5f) * s[2] / focal;
  v[1] = (h * 0.5f - s[1]) * s[2] / focal;
  v[2] = s[2];
  return true;
}

/* world->view is linear, so 4 probes near a visible point give the whole
 * transform, which then also works for lights behind the camera */
static float cam_m[3][3], cam_p[3], cam_v[3];
static float anchor[3]; /* world point 10 m ahead in the last good frame */

static bool camera_from(const float *p, int w, int h, float focal) {
  float q[3], v[3], v0[3];
  if (!probe(p, w, h, focal, v0) || v0[2] < 3.0f)
    return false;
  for (int axis = 0; axis < 3; axis++) {
    memcpy(q, p, sizeof(q));
    q[axis] += 1.0f;
    if (!probe(q, w, h, focal, v))
      return false;
    for (int r = 0; r < 3; r++)
      cam_m[r][axis] = v[r] - v0[r];
  }
  memcpy(cam_p, p, sizeof(cam_p));
  memcpy(cam_v, v0, sizeof(cam_v));
  /* remember where "straight ahead" is for the next frame */
  for (int axis = 0; axis < 3; axis++) {
    float len = 0, dot = 0;
    for (int r = 0; r < 3; r++) {
      len += cam_m[r][axis] * cam_m[r][axis];
      dot += cam_m[r][axis] * ((r == 2 ? 10.0f : 0.0f) - v0[r]);
    }
    anchor[axis] = p[axis] + (len > 0.01f ? dot / len : 0.0f);
  }
  return true;
}

static bool find_camera(int w, int h, float focal) {
  if (camera_from(anchor, w, h, focal))
    return true;
  for (int i = 0; i < CORONAS; i++) {
    float p[3];
    memcpy(p, coronas + i * STRIDE, sizeof(p));
    if (camera_from(p, w, h, focal))
      return true;
  }
  return false;
}

/* lights are remembered between frames, so a corona that blinks for a few
 * frames (or loses its slot) eases in and out instead of flickering */
#define TRACKED 128
#define HOLD 12     /* frames a vanished light stays on before fading */
#define EASE 0.15f  /* share of the remaining change applied per frame */
static struct light {
  float pos[3], radius, now[3], goal[3];
  int used, missing;
} tracked[TRACKED];

static void track(void) {
  for (int t = 0; t < TRACKED; t++)
    tracked[t].missing++;
  for (int i = 0; i < CORONAS; i++) {
    const uint8_t *c = coronas + i * STRIDE;
    float p[3], size;
    /* 59 = intensity, 63 = registered this frame */
    if (c[63] != 1 || !c[59])
      continue;
    memcpy(p, c, sizeof(p));
    memcpy(&size, c + 32, sizeof(size));
    if (p[2] > 400.0f || (fabsf(p[0]) < 5.0f && fabsf(p[1]) < 5.0f))
      continue; /* sun, moon and screen-space flares */
    int hit = -1, spare = -1;
    for (int t = 0; t < TRACKED; t++) {
      struct light *l = &tracked[t];
      if (!l->used) { if (spare < 0) spare = t; continue; }
      float dx = p[0] - l->pos[0], dy = p[1] - l->pos[1], dz = p[2] - l->pos[2];
      if (l->missing && dx * dx + dy * dy + dz * dz < 4.0f) { hit = t; break; }
    }
    if (hit < 0) {
      if (spare < 0) continue;
      hit = spare;
      memset(&tracked[hit], 0, sizeof(tracked[hit]));
      tracked[hit].used = 1;
    }
    struct light *l = &tracked[hit];
    float radius = size < 1.0f ? 8.0f + 6.0f * size : 4.0f + 8.0f * size;
    float power = size < 1.0f ? SIGNAL_POWER : POWER;
    memcpy(l->pos, p, sizeof(p));
    l->radius = radius > 26.0f ? 26.0f : radius;
    l->missing = 0;
    for (int j = 0; j < 3; j++)
      l->goal[j] = c[56 + j] * power * c[59] / 255.0f / 255.0f;
  }
  for (int t = 0; t < TRACKED; t++) {
    struct light *l = &tracked[t];
    if (!l->used) continue;
    float sum = 0;
    for (int j = 0; j < 3; j++) {
      if (l->missing > HOLD) l->goal[j] = 0;
      l->now[j] += (l->goal[j] - l->now[j]) * EASE;
      sum += l->now[j];
    }
    if (l->missing > HOLD && sum < 0.01f) l->used = 0;
  }
}

/* pick the lights that matter most and move them into view space */
static int collect(int w, int h, float focal, float *lp, float *lc) {
  float score[MAX_LIGHTS];
  int n = 0;
  track();
  if (!find_camera(w, h, focal))
    return 0;
  for (int i = 0; i < TRACKED; i++) {
    const struct light *l = &tracked[i];
    float v[3];
    if (!l->used)
      continue;
    for (int r = 0; r < 3; r++)
      v[r] = cam_v[r] + cam_m[r][0] * (l->pos[0] - cam_p[0]) +
             cam_m[r][1] * (l->pos[1] - cam_p[1]) +
             cam_m[r][2] * (l->pos[2] - cam_p[2]);
    float d = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (d > 70.0f || v[2] < -l->radius)
      continue; /* too far, or cannot reach anything on screen */
    /* lights behind the camera give up their slot first */
    float rank = d - l->radius + (v[2] < 0.0f ? 15.0f : 0.0f);
    int k = n;
    if (n == MAX_LIGHTS) {
      k = 0;
      for (int j = 1; j < n; j++)
        if (score[j] > score[k]) k = j;
      if (score[k] <= rank) continue;
    } else {
      n++;
    }
    float fade = d > 50.0f ? (70.0f - d) / 20.0f : 1.0f; /* no popping */
    score[k] = rank;
    memcpy(lp + k * 4, v, sizeof(v));
    lp[k * 4 + 3] = l->radius;
    for (int j = 0; j < 3; j++)
      lc[k * 3 + j] = l->now[j] * fade;
  }
  return n;
}

void lights_apply(int scene_fb) {
  static const GLenum caps[] = {GL_BLEND, GL_DEPTH_TEST, GL_SCISSOR_TEST,
                                GL_CULL_FACE, GL_STENCIL_TEST};
  float lp[MAX_LIGHTS * 4], lc[MAX_LIGHTS * 3];
  GLboolean on[5], mask[4];
  GLint op, ov, oa, ot, os, rf, df, vp[4], bf[4], eq[2];
  GLint w = 0, h = 0, rb = 0, orb = 0, format = 0;
  int mode = config.light_debug;

  if (mode < 1 || mode > 2 || !coronas || !near_z || !far_z || !fov || !to_screen)
    return;
  glGetIntegerv(GL_RENDERBUFFER_BINDING, &orb);
  glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
      GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &rb);
  glBindRenderbuffer(GL_RENDERBUFFER, rb);
  glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_WIDTH, &w);
  glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_HEIGHT, &h);
  glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_INTERNAL_FORMAT, &format);
  glBindRenderbuffer(GL_RENDERBUFFER, orb);
  if (w < 4 || h < 4) return;
  float focal = w * 0.5f / tanf(*fov * 3.14159265f / 360.0f);
  int n = collect(w, h, focal, lp, lc);
  if (mode == 1 && !n) return;

  glGetIntegerv(GL_CURRENT_PROGRAM, &op);
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &ov);
  glGetIntegerv(GL_ACTIVE_TEXTURE, &oa);
  glActiveTexture(GL_TEXTURE0);
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &ot);
  glGetIntegerv(GL_SAMPLER_BINDING, &os);
  glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &rf);
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &df);
  glGetIntegerv(GL_VIEWPORT, vp);
  glGetIntegerv(GL_BLEND_SRC_RGB, &bf[0]);
  glGetIntegerv(GL_BLEND_DST_RGB, &bf[1]);
  glGetIntegerv(GL_BLEND_SRC_ALPHA, &bf[2]);
  glGetIntegerv(GL_BLEND_DST_ALPHA, &bf[3]);
  glGetIntegerv(GL_BLEND_EQUATION_RGB, &eq[0]);
  glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &eq[1]);
  glGetBooleanv(GL_COLOR_WRITEMASK, mask);
  for (int i = 0; i < 5; i++) {
    on[i] = glIsEnabled(caps[i]);
    glDisable(caps[i]);
  }
  glColorMask(1, 1, 1, 1);
  glBindSampler(0, 0);

  if (w != W || h != H) setup(w, h, format);

  while (glGetError() != GL_NO_ERROR) {}
  glBindFramebuffer(GL_READ_FRAMEBUFFER, scene_fb);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
  glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
  GLenum err = glGetError();
  glBindFramebuffer(GL_FRAMEBUFFER, scene_fb);
  if (err != GL_NO_ERROR) { /* magenta square: the depth copy failed */
    GLfloat clear[4];
    GLint box[4];
    glGetFloatv(GL_COLOR_CLEAR_VALUE, clear);
    glGetIntegerv(GL_SCISSOR_BOX, box);
    glEnable(GL_SCISSOR_TEST);
    glScissor(8, h - 40, 32, 32);
    glClearColor(1.0f, 0.0f, 1.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glClearColor(clear[0], clear[1], clear[2], clear[3]);
    glScissor(box[0], box[1], box[2], box[3]);
    glDisable(GL_SCISSOR_TEST);
    n = 0;
  }
  glViewport(0, 0, w, h);
  glBindTexture(GL_TEXTURE_2D, tex);
  glUseProgram(prog);
  glBindVertexArray(vao);
  glUniform2f(ures, w, h);
  glUniform3f(ucam, *near_z, *far_z, focal);
  glUniform1i(un, n);
  glUniform1i(uview, mode == 2);
  if (n) {
    glUniform4fv(ulp, n, lp);
    glUniform3fv(ulc, n, lc);
  }
  if (mode == 1) { /* result = scene + scene * light */
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_DST_COLOR, GL_ONE);
  }
  glUniform1f(ugain, 1.0f);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  if (mode == 1) { /* second pass so near-black roads still catch light */
    glBlendFunc(GL_ONE, GL_ONE);
    glUniform1f(ugain, LIFT);
    glDrawArrays(GL_TRIANGLES, 0, 3);
  }

  glBindVertexArray(ov);
  glUseProgram(op);
  glBindTexture(GL_TEXTURE_2D, ot);
  glBindSampler(0, os);
  glActiveTexture(oa);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, rf);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, df);
  glViewport(vp[0], vp[1], vp[2], vp[3]);
  glBlendEquationSeparate(eq[0], eq[1]);
  glBlendFuncSeparate(bf[0], bf[1], bf[2], bf[3]);
  glColorMask(mask[0], mask[1], mask[2], mask[3]);
  for (int i = 0; i < 5; i++)
    (on[i] ? glEnable : glDisable)(caps[i]);
}
