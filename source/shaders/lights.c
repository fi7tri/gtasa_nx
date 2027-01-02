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
static const uint8_t *hours, *minutes; /* the game clock */
static const float *near_z, *far_z, *fov;
static bool (*to_screen)(const float *, float *, float *, float *, bool, bool);

static void *sym(so_module *m, const char *name) {
  return so_try_find_addr_rx(m, name) ? (void *)so_find_addr_rx(m, name) : 0;
}

/* headlights: the game calls this to draw each car's road pool, and passes the
 * car's forward direction. We keep that and draw no pool. */
#define HEADLIGHTS 20
#define CAR_FORWARD 1.5f /* cars: lamps sit this much further ahead than on bikes */
#define LAMP_APART 0.65f /* cars: each lamp this far from the centre line */
#define HEAD_BACK 6.0f  /* fallback: metres from pool centre back to the lamps */
#define HEAD_NOSE 1.5f  /* metres ahead of the vehicle's centre (cars and bikes) */
#define HEAD_RANGE 30.0f
#define HEAD_POWER 1.5f
static struct { float pos[3], dir[3], cone, power; } heads[HEADLIGHTS];
static uintptr_t single_lamp; /* CVehicle::DoHeadLightReflectionSingle */
static uintptr_t bike_type, bmx_type; /* C++ type tags of two-wheelers */
static int head_count;

static void headlight(void *vehicle, int id, void *texture, const float *pos,
                      float front_x, float front_y, float side_x, float side_y,
                      int r, int g, int b, float max_angle) {
  /* one lamp: a bike, or a car with a broken headlight */
  uintptr_t from = (uintptr_t)__builtin_return_address(0);
  int one = single_lamp && from - single_lamp < 0x170;
  float len = sqrtf(front_x * front_x + front_y * front_y);
  if (head_count >= HEADLIGHTS || len < 0.01f)
    return;
  float x = front_x / len, y = front_y / len;
  float *o = heads[head_count].pos, *d = heads[head_count].dir;
  /* CPlaceable keeps its matrix pointer at 0x18; forward is at 16, position
   * at 48. Checked against the game's own values before we trust it. */
  uintptr_t m = vehicle ? *(const uintptr_t *)((const uint8_t *)vehicle + 0x18) : 0;
  const float *fwd = 0, *at = 0;
  if (m > 0x10000 && !(m & 3)) {
    fwd = (const float *)(m + 16);
    at = (const float *)(m + 48);
    if (!(fwd[0] * x + fwd[1] * y > 0.7f && fabsf(at[0] - pos[0]) < 20.0f &&
          fabsf(at[1] - pos[1]) < 20.0f && fabsf(at[2] - pos[2]) < 5.0f))
      at = 0;
  }
  if (at) {
    for (int j = 0; j < 3; j++)
      o[j] = at[j] + fwd[j] * HEAD_NOSE;
    d[0] = fwd[0];
    d[1] = fwd[1];
    d[2] = fwd[2] - 0.12f; /* dipped a little, follows slopes */
  } else {
    o[0] = pos[0] - x * HEAD_BACK;
    o[1] = pos[1] - y * HEAD_BACK;
    o[2] = pos[2] - 1.0f;
    d[0] = x;
    d[1] = y;
    d[2] = -0.12f;
  }
  uintptr_t type = vehicle ? *(const uintptr_t *)vehicle : 0;
  heads[head_count].cone = 0.70f; /* wide, faded all the way for a round beam */
  heads[head_count].power = 1.0f;
  int car = at && type != bike_type && type != bmx_type;
  if (car) {
    const float *right = (const float *)m;
    heads[head_count].power = 0.8f; /* blended, so overlap stays gentle */
    for (int j = 0; j < 3; j++)
      o[j] += fwd[j] * CAR_FORWARD;
    if (one) { /* the game shifts the pool towards the lamp that still works */
      float off = (pos[0] - at[0]) * right[0] + (pos[1] - at[1]) * right[1];
      for (int j = 0; j < 3; j++)
        o[j] += right[j] * (off < 0.0f ? -LAMP_APART : LAMP_APART);
    } else if (head_count + 1 < HEADLIGHTS) {
      heads[head_count + 1] = heads[head_count];
      for (int j = 0; j < 3; j++) {
        heads[head_count + 1].pos[j] = o[j] + right[j] * LAMP_APART;
        o[j] -= right[j] * LAMP_APART;
      }
      head_count++;
    }
  }
  head_count++;
}

void lights_patch(so_module *game) {
  static const char *car =
      "_ZN8CShadows19StoreCarLightShadowEP8CVehicleiP9RwTextureP7CVectorffffhhhf";
  static const char *stat =
      "_ZN8CShadows17StoreStaticShadowEyhP9RwTextureP7CVectorffffshhhfffbf";
  if (!config.light_debug)
    return;
  coronas = sym(game, "_ZN8CCoronas8aCoronasE");
  hours = sym(game, "_ZN6CClock18ms_nGameClockHoursE");
  minutes = sym(game, "_ZN6CClock20ms_nGameClockMinutesE");
  near_z = sym(game, "_ZN5CDraw13ms_fNearClipZE");
  far_z = sym(game, "_ZN5CDraw12ms_fFarClipZE");
  fov = sym(game, "_ZN5CDraw7ms_fFOVE");
  to_screen = sym(game, "_ZN7CSprite15CalcScreenCoorsERK5RwV3dPS0_PfS4_bb");
  if (sym(game, "_ZTV5CBike")) /* objects point 16 bytes into the table */
    bike_type = so_find_addr_rx(game, "_ZTV5CBike") + 16;
  if (sym(game, "_ZTV4CBmx"))
    bmx_type = so_find_addr_rx(game, "_ZTV4CBmx") + 16;
  single_lamp = (uintptr_t)sym(game,
      "_ZN8CVehicle27DoHeadLightReflectionSingleER7CMatrixh");
  if (sym(game, car))
    hook_arm64((uintptr_t)so_find_addr(game, car), (uintptr_t)headlight);
  if (config.light_debug != 1)
    return;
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
  "uniform vec4 lp[32]; uniform vec3 lc[32]; uniform vec4 ld[32]; uniform vec3 up; uniform int n; uniform int view;"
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
  "vec3 keep=vec3(1.0);" /* share of the 1.5 ceiling still free */
  "for(int i=0;i<n;i++){vec3 L=lp[i].xyz-P;float r=length(L);"
  "if(r>=lp[i].w)continue;"
  "float a=clamp(1.0-(r*r)/(lp[i].w*lp[i].w),0.0,1.0);"
  "float c=dot(-L/max(r,0.001),ld[i].xyz);" /* cone: aim, edge */
  "a*=smoothstep(ld[i].w,lp[i].w>28.0?1.0:mix(ld[i].w,1.0,0.5),c);" /* >28: headlight */
  "if(lp[i].w>28.0)a*=1.0-smoothstep(0.1,0.9,dot(-L,up));" /* cut the top */
  "vec3 add=lc[i]*a*a*max(dot(N,L/max(r,0.001))*0.8+0.2,0.0);"
  /* screen blend: one light is unchanged, overlaps level off, and the
   * result does not depend on the order of the lights */
  "keep*=1.0-clamp(add/1.5,0.0,1.0);}"
  "o=vec4((1.0-keep)*1.5*gain,1.0);}";

static GLuint prog, vao, tex, fbo;
static GLint ures, ucam, ulp, ulc, uld, un, uview, ugain, ok;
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
    uld = glGetUniformLocation(prog, "ld");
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

/* 0 by day, 1 at night: lamps come on 20:00-20:30, go off 06:00-06:30 */
static float night(void) {
  if (!hours || !minutes)
    return 1.0f;
  float t = *hours + *minutes / 60.0f;
  float k = t >= 12.0f ? (t - 20.0f) * 2.0f : (6.5f - t) * 2.0f;
  return k < 0.0f ? 0.0f : k > 1.0f ? 1.0f : k;
}

static void track(void) {
  float dark = night();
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
      l->goal[j] = dark * c[56 + j] * power * c[59] / 255.0f / 255.0f;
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

struct picked {
  float lp[MAX_LIGHTS * 4], lc[MAX_LIGHTS * 3], ld[MAX_LIGHTS * 4];
  float score[MAX_LIGHTS];
  int n;
};

/* add one cone light (world space) if it is among the ones that matter most */
static void pick(struct picked *o, const float *pos, const float *dir,
                 float radius, float cone, const float *color) {
  float v[3], a[3], len = 0;
  for (int r = 0; r < 3; r++) {
    v[r] = cam_v[r];
    a[r] = 0;
    for (int j = 0; j < 3; j++) {
      v[r] += cam_m[r][j] * (pos[j] - cam_p[j]);
      a[r] += cam_m[r][j] * dir[j];
    }
    len += a[r] * a[r];
  }
  float d = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  if (len < 0.0001f || d > 70.0f || v[2] < -radius)
    return; /* too far, or cannot reach anything on screen */
  /* lights behind the camera give up their slot first */
  float rank = d - radius + (v[2] < 0.0f ? 15.0f : 0.0f);
  int k = o->n;
  if (o->n == MAX_LIGHTS) {
    k = 0;
    for (int j = 1; j < o->n; j++)
      if (o->score[j] > o->score[k]) k = j;
    if (o->score[k] <= rank) return;
  } else {
    o->n++;
  }
  float fade = d > 50.0f ? (70.0f - d) / 20.0f : 1.0f; /* no popping */
  o->score[k] = rank;
  memcpy(o->lp + k * 4, v, sizeof(v));
  o->lp[k * 4 + 3] = radius;
  for (int j = 0; j < 3; j++) {
    o->lc[k * 3 + j] = color[j] * fade;
    o->ld[k * 4 + j] = a[j] / sqrtf(len);
  }
  o->ld[k * 4 + 3] = cone; /* cosine of the cone's half angle */
}

static void collect(int w, int h, float focal, struct picked *o) {
  static const float down[3] = {0.0f, 0.0f, -1.0f};
  int cars = head_count;
  head_count = 0;
  o->n = 0;
  track();
  if (!find_camera(w, h, focal))
    return;
  for (int i = 0; i < cars; i++) { /* forward beams */
    float p = HEAD_POWER * heads[i].power;
    float warm[3] = {p, p * 0.95f, p * 0.8f};
    pick(o, heads[i].pos, heads[i].dir, HEAD_RANGE, heads[i].cone, warm);
  }
  for (int i = 0; i < TRACKED; i++) {
    const struct light *l = &tracked[i];
    int own_lamp = 0;
    if (!l->used)
      continue;
    /* the cone above replaces the small coronas on a car's own headlamps */
    for (int j = 0; j < cars && l->radius < 14.0f; j++) {
      float dx = l->pos[0] - heads[j].pos[0], dy = l->pos[1] - heads[j].pos[1];
      if (dx * dx + dy * dy < 9.0f && l->now[1] > l->now[0] * 0.6f)
        own_lamp = 1;
    }
    if (!own_lamp) /* about 70 degrees each side, downward */
      pick(o, l->pos, down, l->radius, 0.35f, l->now);
  }
}

void lights_apply(int scene_fb) {
  static const GLenum caps[] = {GL_BLEND, GL_DEPTH_TEST, GL_SCISSOR_TEST,
                                GL_CULL_FACE, GL_STENCIL_TEST};
  static struct picked o;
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
  collect(w, h, focal, &o);
  int n = o.n;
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
  float ul = sqrtf(cam_m[0][2] * cam_m[0][2] + cam_m[1][2] * cam_m[1][2] +
                   cam_m[2][2] * cam_m[2][2]);
  if (ul > 0.01f) /* world "up" as the camera sees it */
    glUniform3f(glGetUniformLocation(prog, "up"), cam_m[0][2] / ul,
                cam_m[1][2] / ul, cam_m[2][2] / ul);
  glUniform1i(uview, mode == 2);
  if (n) {
    glUniform4fv(ulp, n, o.lp);
    glUniform3fv(ulc, n, o.lc);
    glUniform4fv(uld, n, o.ld);
  }
  if (mode == 1) { /* result = scene + scene * light */
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_DST_COLOR, GL_ONE);
  }
  float dim = config.ps2_color_filter ? 0.65f : 1.0f;
  glUniform1f(ugain, dim);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  if (mode == 1) { /* second pass so near-black roads still catch light */
    glBlendFunc(GL_ONE, GL_ONE);
    glUniform1f(ugain, LIFT * dim);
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
