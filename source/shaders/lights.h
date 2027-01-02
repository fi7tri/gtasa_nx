#ifndef LIGHTS_H
#define LIGHTS_H
#include "../so_util.h"
void lights_patch(so_module *game); /* call after patch_game(), before so_finalize */
void lights_frame(void);            /* call once per game frame */
#endif
