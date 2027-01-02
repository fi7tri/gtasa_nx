#ifndef SURFACE_H
#define SURFACE_H
#include <GLES2/gl2.h>
/* stands in for the game's glShaderSource to apply the surface options */
void surface_ShaderSource(GLuint shader, GLsizei count,
                          const GLchar *const *strings, const GLint *lengths);
#endif
