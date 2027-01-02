#ifndef LIGHTS_H
#define LIGHTS_H
#include <EGL/egl.h>
#include "../so_util.h"
void lights_patch(so_module *game); /* call after patch_game(), before so_finalize */
void lights_frame(EGLDisplay dpy, EGLSurface surf); /* once per frame, before bloom */
#endif
