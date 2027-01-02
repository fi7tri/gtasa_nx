#ifndef LIGHTS_H
#define LIGHTS_H
#include "../so_util.h"
void lights_patch(so_module *game); /* call after patch_game(), before so_finalize */
void lights_apply(int scene_fb); /* while the finished 3D scene is bound */
#endif
