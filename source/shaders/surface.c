/* surface.c -- optional edits to the game's own shaders as it builds them */
#include <stdlib.h>
#include <string.h>
#include "../config.h"
#include "surface.h"

/* replace every `from` in *text */
static void swap(char **text, const char *from, const char *to) {
  size_t a = strlen(from), b = strlen(to), n = 0;
  for (char *p = *text; (p = strstr(p, from)); p += a) n++;
  if (!n) return;
  char *out = malloc(strlen(*text) + n * b + 1), *w = out, *r = *text, *p;
  if (!out) return;
  while ((p = strstr(r, from))) {
    memcpy(w, r, p - r);
    w += p - r;
    memcpy(w, to, b);
    w += b;
    r = p + a;
  }
  strcpy(w, r);
  free(*text);
  *text = out;
}

void surface_ShaderSource(GLuint shader, GLsizei count,
                          const GLchar *const *strings, const GLint *lengths) {
  size_t total = 0;
  for (int i = 0; i < count; i++)
    total += lengths && lengths[i] >= 0 ? (size_t)lengths[i] : strlen(strings[i]);
  char *text = malloc(total + 1), *w = text;
  if (!text) {
    glShaderSource(shader, count, strings, lengths);
    return;
  }
  for (int i = 0; i < count; i++) {
    size_t n = lengths && lengths[i] >= 0 ? (size_t)lengths[i] : strlen(strings[i]);
    memcpy(w, strings[i], n);
    w += n;
  }
  *w = 0;
  if (config.flat_light) { /* even light instead of per-vertex sun shading */
    swap(&text, "max(dot(DirLightDirection, WorldNormal), 0.0)", "0.45");
    swap(&text, "max(dot(DirBackLightDirection, WorldNormal), 0.0)", "0.0");
    swap(&text, "max(dot(DirLight2Direction, WorldNormal), 0.0)", "0.3");
    swap(&text, "max(dot(DirLight3Direction, WorldNormal), 0.0)", "0.3");
  }
  if (config.soft_baked) /* lifts the dark parts of the map's painted light */
    swap(&text, "lowp vec4 InterpColor = mix(GlobalColor, Color2, ColorInterp);",
         "lowp vec4 InterpColor = mix(GlobalColor, Color2, ColorInterp);"
         "InterpColor.rgb = sqrt(InterpColor.rgb) * 0.75;");
  if (config.no_specular)
    swap(&text, "Out_Spec = specAmt * DirLightDiffuseColor;", "Out_Spec = vec3(0.0);");
  const GLchar *one = text;
  glShaderSource(shader, 1, &one, 0);
  free(text);
}
