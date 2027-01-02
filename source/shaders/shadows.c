/* shadows.c -- two-cascade sun shadows. Every solid draw of the scene is
 * repeated from the sun by swapping the game's ViewMatrix and ProjMatrix,
 * then one screen pass darkens what the sun cannot see. */
#include <math.h>
#include <stdint.h>
#include <string.h>
#include "../config.h"
#include "shadows.h"

#define MAP 2048
#define CASCADES 1             /* one near cascade until the CPU cost is solved */
#define REACH 55.0f            /* objects further from the camera cast nothing */
static const float range[2] = {22.0f, 22.0f}; /* half width in metres */
#define STRENGTH 0.45f           /* how much light a shadow removes */

extern void vehicle_shadow_stub(void);
__attribute__((visibility("hidden"))) uintptr_t shadow_bike_type, shadow_bmx_type,
    vehicle_shadow_cont;

static const float *sun_table;   /* CTimeCycle::m_VectorToSun[16] */
static const int *sun_index;

static void *sym(so_module *m, const char *name) {
  return so_try_find_addr_rx(m, name) ? (void *)so_find_addr_rx(m, name) : 0;
}

void shadows_patch(so_module *game) {
  sun_table = sym(game, "_ZN10CTimeCycle13m_VectorToSunE");
  sun_index = sym(game, "_ZN10CTimeCycle20m_CurrentStoredValueE");
  if (!config.shadows)
    return;
  static const char *const blobs[] = {
      "_ZN8CShadows23StoreShadowForPedObjectEP7CEntityffffff",
      "_ZN8CShadows18StoreShadowForPoleEP7CEntityfffffj",
      "_ZN8CShadows19StoreRealTimeShadowEP9CPhysicalffffff"}; /* CJ's */
  for (int i = 0; i < 3; i++)
    if (sym(game, blobs[i]))
      *(uint32_t *)so_find_addr(game, blobs[i]) = 0xD65F03C0; /* RET */
  static const char *vehicle =
      "_ZN8CShadows21StoreShadowForVehicleEP8CVehicle12VEH_SHD_TYPE";
  if (sym(game, vehicle) && sym(game, "_ZTV5CBike") && sym(game, "_ZTV4CBmx")) {
    uint32_t *code = (uint32_t *)so_find_addr(game, vehicle);
    if (code[0] == 0xd10343ff && code[3] == 0xa90967fa) { /* this libGame.so */
      shadow_bike_type = so_find_addr_rx(game, "_ZTV5CBike") + 16;
      shadow_bmx_type = so_find_addr_rx(game, "_ZTV4CBmx") + 16;
      vehicle_shadow_cont = so_find_addr_rx(game, vehicle) + 16;
      hook_arm64((uintptr_t)code, (uintptr_t)vehicle_shadow_stub);
    }
  }
}

/* column-major, as GLSL stores them */
static void mul(float *o, const float *a, const float *b) {
  float r[16];
  for (int c = 0; c < 4; c++)
    for (int i = 0; i < 4; i++)
      r[c * 4 + i] = a[i] * b[c * 4] + a[4 + i] * b[c * 4 + 1] +
                     a[8 + i] * b[c * 4 + 2] + a[12 + i] * b[c * 4 + 3];
  memcpy(o, r, sizeof(r));
}

static int invert(float *o, const float *m) {
  float a[4][8];
  for (int r = 0; r < 4; r++)
    for (int c = 0; c < 4; c++) {
      a[r][c] = m[c * 4 + r];
      a[r][4 + c] = r == c;
    }
  for (int c = 0; c < 4; c++) {
    int p = c;
    for (int r = c + 1; r < 4; r++)
      if (fabsf(a[r][c]) > fabsf(a[p][c])) p = r;
    if (fabsf(a[p][c]) < 1e-12f) return 0;
    for (int k = 0; k < 8; k++) {
      float t = a[c][k]; a[c][k] = a[p][k]; a[p][k] = t;
    }
    float d = a[c][c];
    for (int k = 0; k < 8; k++) a[c][k] /= d;
    for (int r = 0; r < 4; r++) {
      if (r == c) continue;
      float f = a[r][c];
      for (int k = 0; k < 8; k++) a[r][k] -= f * a[c][k];
    }
  }
  for (int r = 0; r < 4; r++)
    for (int c = 0; c < 4; c++) o[c * 4 + r] = a[r][4 + c];
  return 1;
}

static void point(float *o, const float *m, float x, float y, float z) {
  float w = m[3] * x + m[7] * y + m[11] * z + m[15];
  for (int i = 0; i < 3; i++)
    o[i] = (m[i] * x + m[4 + i] * y + m[8 + i] * z + m[12 + i]) / w;
}

static float sun[3], light_view[2][16], light_proj[2][16];
static float cam_view[16], cam_proj[16];
static int have_camera, map_ready, fitted;
static GLuint map, map_fbo, depth_tex, depth_fbo, prog, vao;
static int W, H;

/* aim both cascades at the ground in front of the camera */
static int fit(void) {
  float pv[16], inv[16], a[3], b[3], f[3], len = 0;
  if (!sun_table || !sun_index) return 0;
  memcpy(sun, sun_table + 3 * (*sun_index & 15), sizeof(sun));
  float s = sqrtf(sun[0] * sun[0] + sun[1] * sun[1] + sun[2] * sun[2]);
  if (s < 0.1f || sun[2] / s < 0.15f) return 0; /* night, or sun too low */
  for (int i = 0; i < 3; i++) sun[i] /= s;
  mul(pv, cam_proj, cam_view);
  if (!invert(inv, pv)) return 0;
  point(a, inv, 0, 0, -1.0f);
  point(b, inv, 0, 0, 1.0f);
  for (int i = 0; i < 3; i++) { f[i] = b[i] - a[i]; len += f[i] * f[i]; }
  len = sqrtf(len);
  if (len < 0.001f) return 0;
  /* light axes: x and y span the map, z points towards the sun */
  float rl = sqrtf(sun[0] * sun[0] + sun[1] * sun[1]);
  float rx = rl > 0.01f ? -sun[1] / rl : 1.0f, ry = rl > 0.01f ? sun[0] / rl : 0.0f;
  float ux = -sun[2] * ry, uy = sun[2] * rx, uz = sun[0] * ry - sun[1] * rx;
  for (int c = 0; c < 2; c++) { /* second copy only feeds the shader */
    float ctr[3];
    for (int i = 0; i < 3; i++) ctr[i] = a[i] + f[i] / len * range[c] * 0.8f;
    float x = rx * ctr[0] + ry * ctr[1];
    float y = ux * ctr[0] + uy * ctr[1] + uz * ctr[2];
    float z = sun[0] * ctr[0] + sun[1] * ctr[1] + sun[2] * ctr[2];
    float texel = 2.0f * range[c] / MAP; /* snap, so edges do not crawl */
    x = floorf(x / texel) * texel;
    y = floorf(y / texel) * texel;
    float v[16] = {rx, ux, sun[0], 0, ry, uy, sun[1], 0,
                   0, uz, sun[2], 0, -x, -y, -z - 150.0f, 1};
    float p[16] = {1.0f / range[c], 0, 0, 0, 0, 1.0f / range[c], 0, 0,
                   0, 0, -2.0f / 300.0f, 0, 0, 0, -1.0f, 1};
    memcpy(light_view[c], v, sizeof(v));
    memcpy(light_proj[c], p, sizeof(p));
  }
  return 1;
}

static void make_map(void) {
  glGenTextures(1, &map);
  glBindTexture(GL_TEXTURE_2D, map);
  glTexStorage2D(GL_TEXTURE_2D, 1, GL_DEPTH_COMPONENT24, MAP, MAP);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
  glGenFramebuffers(1, &map_fbo);
}

void shadows_cast(GLenum mode, GLint first, GLsizei count, GLenum type,
                  const void *indices, int indexed) {
  GLint prg = 0, uv, up, fb, vp[4];
  GLboolean write, mask[4];
  float view[16], proj[16];

  if (!config.shadows) return;
  glGetIntegerv(GL_CURRENT_PROGRAM, &prg);
  glGetBooleanv(GL_DEPTH_WRITEMASK, &write);
  if (!prg || !write || !glIsEnabled(GL_DEPTH_TEST)) return; /* solid only */
  /* name lookups are slow, so remember them per program */
  static struct { GLint prg, view, proj, obj; } known[256];
  int k = prg & 255;
  if (known[k].prg != prg) {
    known[k].prg = prg;
    known[k].view = glGetUniformLocation(prg, "ViewMatrix");
    known[k].proj = glGetUniformLocation(prg, "ProjMatrix");
    known[k].obj = glGetUniformLocation(prg, "ObjMatrix");
  }
  uv = known[k].view;
  up = known[k].proj;
  if (uv < 0 || up < 0) return;
  glGetUniformfv(prg, uv, view);
  glGetUniformfv(prg, up, proj);
  if (fabsf(proj[11]) < 0.5f) return; /* not the perspective camera */
  memcpy(cam_view, view, sizeof(view));
  memcpy(cam_proj, proj, sizeof(proj));
  have_camera = 1;
  if (!fitted) fitted = fit() ? 1 : -1;
  if (fitted < 0) return;
  if (known[k].obj >= 0) { /* far away: not worth a second draw */
    float obj[16], inv[16];
    glGetUniformfv(prg, known[k].obj, obj);
    if (invert(inv, view)) {
      float dx = obj[12] - inv[12], dy = obj[13] - inv[13];
      if (dx * dx + dy * dy > REACH * REACH) return;
    }
  }

  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fb);
  glGetIntegerv(GL_VIEWPORT, vp);
  glGetBooleanv(GL_COLOR_WRITEMASK, mask);
  GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
  GLboolean offset = glIsEnabled(GL_POLYGON_OFFSET_FILL);
  GLfloat factor, units;
  glGetFloatv(GL_POLYGON_OFFSET_FACTOR, &factor);
  glGetFloatv(GL_POLYGON_OFFSET_UNITS, &units);

  if (!map) {
    GLint unit, bound;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &unit);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
    make_map();
    glBindFramebuffer(GL_FRAMEBUFFER, map_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, map, 0);
    glBindTexture(GL_TEXTURE_2D, bound);
    glActiveTexture(unit);
  }
  glBindFramebuffer(GL_FRAMEBUFFER, map_fbo);
  glColorMask(0, 0, 0, 0);
  glDisable(GL_SCISSOR_TEST);
  if (!map_ready) {
    glClear(GL_DEPTH_BUFFER_BIT); /* clears to the game's far value */
    map_ready = 1;
  }
  glEnable(GL_POLYGON_OFFSET_FILL);
  glPolygonOffset(2.0f, 4.0f);
  for (int c = 0; c < CASCADES; c++) {
    glViewport(0, 0, MAP, MAP);
    glUniformMatrix4fv(uv, 1, GL_FALSE, light_view[c]);
    glUniformMatrix4fv(up, 1, GL_FALSE, light_proj[c]);
    if (indexed)
      glDrawElements(mode, count, type, indices);
    else
      glDrawArrays(mode, first, count);
  }
  glUniformMatrix4fv(uv, 1, GL_FALSE, view);
  glUniformMatrix4fv(up, 1, GL_FALSE, proj);
  glPolygonOffset(factor, units);
  if (!offset) glDisable(GL_POLYGON_OFFSET_FILL);
  if (scissor) glEnable(GL_SCISSOR_TEST);
  glColorMask(mask[0], mask[1], mask[2], mask[3]);
  glViewport(vp[0], vp[1], vp[2], vp[3]);
  glBindFramebuffer(GL_FRAMEBUFFER, fb);
}

static const char *VS =
  "#version 300 es\n"
  "void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
  "gl_Position=vec4(p*2.0-1.0,0.0,1.0);}";
static const char *FS =
  "#version 300 es\n"
  "precision highp float; precision highp sampler2DShadow;"
  "uniform sampler2D dt; uniform sampler2DShadow sm;"
  "uniform mat4 inv; uniform mat4 l0; uniform mat4 l1;"
  "uniform vec3 sun; uniform vec3 eye; uniform vec2 res; uniform float k; uniform int view;"
  "out vec4 o;"
  "float look(mat4 m,vec3 w,float half_){"
  "vec3 p=(m*vec4(w,1.0)).xyz*0.5+0.5;"
  "float s=0.0; vec2 t=vec2(1.0/2048.0);"
  "for(int x=-1;x<2;x++)for(int y=-1;y<2;y++)"
  "s+=texture(sm,vec3(p.xy+vec2(x,y)*t,p.z-0.0003));"
  "return s/9.0;}"
  "void main(){"
  "float d=texelFetch(dt,ivec2(gl_FragCoord.xy),0).r;"
  "vec4 h=inv*vec4(gl_FragCoord.xy/res*2.0-1.0,d*2.0-1.0,1.0);"
  "vec3 w=h.xyz/h.w;"
  "vec3 N=normalize(cross(dFdx(w),dFdy(w)));"
  "if(dot(N,eye-w)<0.0)N=-N;"
  "if(d>=0.99999)discard;"
  "float facing=smoothstep(0.0,0.25,dot(N,sun));"
  "float lit=1.0;"
  "vec3 a=(l0*vec4(w,1.0)).xyz, b=(l1*vec4(w,1.0)).xyz;"
  "float edge=max(abs(a.x),abs(a.y));"
  "if(edge<1.0&&w.z>-0.2)" /* nothing below sea level: no shadows on the seabed */
  "lit=mix(look(l0,w+N*0.1,0.0),1.0,smoothstep(0.8,1.0,edge));"
  "float dark=(1.0-lit)*facing*k;"
  "o=vec4(vec3(1.0-dark),1.0);"
  "if(view==1)o=vec4(vec3(lit),1.0);}";

static GLuint compile(GLenum t, const char *src) {
  GLuint s = glCreateShader(t);
  glShaderSource(s, 1, &src, 0);
  glCompileShader(s);
  return s;
}

void shadows_apply(int scene_fb) {
  static const GLenum caps[] = {GL_BLEND, GL_DEPTH_TEST, GL_SCISSOR_TEST,
                                GL_CULL_FACE, GL_STENCIL_TEST};
  GLboolean on[5], mask[4];
  GLint op, ov, oa, t0, t1, s0, s1, rf, df, vp[4], bf[4], eq[2], orb;
  GLint w = 0, h = 0, rb = 0, format = 0;
  int ready = map_ready && have_camera && fitted > 0;
  map_ready = have_camera = fitted = 0;
  if (!ready) return;

  glGetIntegerv(GL_RENDERBUFFER_BINDING, &orb);
  glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
      GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &rb);
  glBindRenderbuffer(GL_RENDERBUFFER, rb);
  glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_WIDTH, &w);
  glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_HEIGHT, &h);
  glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_INTERNAL_FORMAT, &format);
  glBindRenderbuffer(GL_RENDERBUFFER, orb);
  if (w < 4 || h < 4) return;

  glGetIntegerv(GL_CURRENT_PROGRAM, &op);
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &ov);
  glGetIntegerv(GL_ACTIVE_TEXTURE, &oa);
  glActiveTexture(GL_TEXTURE1);
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &t1);
  glGetIntegerv(GL_SAMPLER_BINDING, &s1);
  glActiveTexture(GL_TEXTURE0);
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &t0);
  glGetIntegerv(GL_SAMPLER_BINDING, &s0);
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
  glBindSampler(0, 0);
  glBindSampler(1, 0);

  if (!prog) {
    prog = glCreateProgram();
    glAttachShader(prog, compile(GL_VERTEX_SHADER, VS));
    glAttachShader(prog, compile(GL_FRAGMENT_SHADER, FS));
    glLinkProgram(prog);
    glGenVertexArrays(1, &vao);
    glGenFramebuffers(1, &depth_fbo);
  }
  if (w != W || h != H) {
    if (depth_tex) glDeleteTextures(1, &depth_tex);
    W = w; H = h;
    glGenTextures(1, &depth_tex);
    glBindTexture(GL_TEXTURE_2D, depth_tex);
    glTexStorage2D(GL_TEXTURE_2D, 1, format, w, h);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, depth_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER,
        format == GL_DEPTH24_STENCIL8 ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT,
        GL_TEXTURE_2D, depth_tex, 0);
  }
  glBindFramebuffer(GL_READ_FRAMEBUFFER, scene_fb);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, depth_fbo);
  glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
  glBindFramebuffer(GL_FRAMEBUFFER, scene_fb);

  float pv[16], inv[16], vi[16], l0[16], l1[16];
  mul(pv, cam_proj, cam_view);
  invert(inv, pv);
  invert(vi, cam_view);
  mul(l0, light_proj[0], light_view[0]);
  mul(l1, light_proj[1], light_view[1]);

  glViewport(0, 0, w, h);
  glColorMask(1, 1, 1, 0);
  glUseProgram(prog);
  glBindVertexArray(vao);
  glBindTexture(GL_TEXTURE_2D, depth_tex);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, map);
  glUniform1i(glGetUniformLocation(prog, "dt"), 0);
  glUniform1i(glGetUniformLocation(prog, "sm"), 1);
  glUniformMatrix4fv(glGetUniformLocation(prog, "inv"), 1, GL_FALSE, inv);
  glUniformMatrix4fv(glGetUniformLocation(prog, "l0"), 1, GL_FALSE, l0);
  glUniformMatrix4fv(glGetUniformLocation(prog, "l1"), 1, GL_FALSE, l1);
  glUniform3fv(glGetUniformLocation(prog, "sun"), 1, sun);
  glUniform3fv(glGetUniformLocation(prog, "eye"), 1, vi + 12);
  glUniform2f(glGetUniformLocation(prog, "res"), w, h);
  /* fade in as the sun rises */
  float rise = (sun[2] - 0.15f) / 0.2f;
  glUniform1f(glGetUniformLocation(prog, "k"), STRENGTH * (rise > 1 ? 1 : rise));
  glUniform1i(glGetUniformLocation(prog, "view"), config.shadows == 2);
  if (config.shadows != 2) {
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_DST_COLOR, GL_ZERO);
  }
  glDrawArrays(GL_TRIANGLES, 0, 3);

  glBindTexture(GL_TEXTURE_2D, t1);
  glBindSampler(1, s1);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, t0);
  glBindSampler(0, s0);
  glActiveTexture(oa);
  glBindVertexArray(ov);
  glUseProgram(op);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, rf);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, df);
  glViewport(vp[0], vp[1], vp[2], vp[3]);
  glBlendEquationSeparate(eq[0], eq[1]);
  glBlendFuncSeparate(bf[0], bf[1], bf[2], bf[3]);
  glColorMask(mask[0], mask[1], mask[2], mask[3]);
  for (int i = 0; i < 5; i++)
    (on[i] ? glEnable : glDisable)(caps[i]);
}
