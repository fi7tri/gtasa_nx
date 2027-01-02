#ifndef TRACE_H
#define TRACE_H
#include <GLES2/gl2.h>
void trace_frame(void); /* call once per frame, at swap */
void trace_BindFramebuffer(GLenum target, GLuint fb);
void trace_Clear(GLbitfield mask);
void trace_DrawArrays(GLenum mode, GLint first, GLsizei count);
void trace_DrawElements(GLenum mode, GLsizei count, GLenum type, const void *idx);
#endif
