#ifndef SHADOWS_H
#define SHADOWS_H
#include <GLES3/gl3.h>
#include "../so_util.h"
void shadows_patch(so_module *game);
void shadows_cast(GLenum mode, GLint first, GLsizei count, GLenum type,
                  const void *indices, int indexed); /* after a scene draw */
void shadows_apply(int scene_fb); /* when the 3D scene is finished */
#endif
