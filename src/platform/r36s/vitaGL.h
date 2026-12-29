/* vitaGL for the R36S (vgl_gles.c): OpenGL ES 2.0 through SDL2 (KMSDRM, Mali-G31). Only what the game's drawing path
 * uses (nv2a_gl.inc / nv2a_vp.inc / glring.c), as in the Mac's mac_gl/vitaGL.h. GLES2 has no fixed-function pipeline,
 * no glOrtho and no GL_BGRA: vgl_gles.c emulates the parts the game uses (2D quads with matrices and client arrays). */
#ifndef VITAGL_R36S_H
#define VITAGL_R36S_H
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <stdint.h>
#define GL_CG_VERTEX_SHADER_EXT 0x9A01
#define GL_CG_FRAGMENT_SHADER_EXT 0x9A02
#define SCE_GXM_MULTISAMPLE_NONE 0
/* fixed-function names that GLES2 lacks */
#define GL_PROJECTION 0x1701
#define GL_MODELVIEW 0x1700
#define GL_TEXTURE 0x1702
#define GL_VERTEX_ARRAY 0x8074
#define GL_COLOR_ARRAY 0x8076
#define GL_TEXTURE_COORD_ARRAY 0x8078
#define GL_LIGHTING 0x0B50
#define GL_ALPHA_TEST 0x0BC0
#define GL_FOG 0x0B60
#ifndef GL_BGRA
#define GL_BGRA 0x80E1
#endif
#ifndef GL_DEPTH24_STENCIL8
#define GL_DEPTH24_STENCIL8 0x88F0
#endif
#ifndef GL_DEPTH_COMPONENT24
#define GL_DEPTH_COMPONENT24 0x81A6
#endif
#ifdef __cplusplus
extern "C" {
#endif
GLboolean vglInitWithCustomSizes(int, int, int, int, int, int, int, int);
void vglSwapBuffers(GLboolean);
void vglWaitVblankStart(GLboolean);
void vglUseTripleBuffering(GLboolean);
void *vglGetGxmTexture(GLenum);
int vglSwapResolution(int, int);
void vglSetupGarbageCollector(int, int);
void vglSetShaderCachePath(const char *);
GLuint vgl_glCreateShader(GLenum);
void vgl_glShaderSource(GLuint, GLsizei, const GLchar *const *, const GLint *);
void vgl_glBindFramebuffer(GLenum, GLuint);
void vgl_glGenBuffers(GLsizei, GLuint *);
void vgl_glLinkProgram(GLuint);
void vgl_glUseProgram(GLuint);
void vgl_glDrawElements(GLenum, GLsizei, GLenum, const GLvoid *);
void vgl_glDrawArrays(GLenum, GLint, GLsizei);
void vgl_glEnable(GLenum);
void vgl_glDisable(GLenum);
void vgl_glGetIntegerv(GLenum, GLint *);
void vgl_glTexImage2D(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
void vgl_glRenderbufferStorage(GLenum, GLenum, GLsizei, GLsizei);
void vgl_glClear(GLbitfield);
void glMatrixMode(GLenum);
void glLoadIdentity(void);
void glPushMatrix(void);
void glPopMatrix(void);
void glOrthof(GLfloat, GLfloat, GLfloat, GLfloat, GLfloat, GLfloat);
void glEnableClientState(GLenum);
void glDisableClientState(GLenum);
void glVertexPointer(GLint, GLenum, GLsizei, const void *);
void glColorPointer(GLint, GLenum, GLsizei, const void *);
void glTexCoordPointer(GLint, GLenum, GLsizei, const void *);
#ifdef __cplusplus
}
#endif
#ifndef VGL_GLES_IMPL
#define glCreateShader vgl_glCreateShader
#define glShaderSource vgl_glShaderSource
#define glBindFramebuffer vgl_glBindFramebuffer
#define glLinkProgram vgl_glLinkProgram
#define glUseProgram vgl_glUseProgram
#define glDrawElements vgl_glDrawElements
#define glDrawArrays vgl_glDrawArrays
#define glEnable vgl_glEnable
#define glDisable vgl_glDisable
#define glGetIntegerv vgl_glGetIntegerv
#define glTexImage2D vgl_glTexImage2D
#define glRenderbufferStorage vgl_glRenderbufferStorage
#define glClear vgl_glClear
#define glBindAttribLocation vgl_glBindAttribLocation      /* plain-GLSL programs (the native renderer) bind by name; Cg ones by position */
void vgl_glBindAttribLocation(GLuint, GLuint, const GLchar *);
#define glCompileShader vgl_glCompileShader
#define glGetShaderiv vgl_glGetShaderiv
void vgl_glCompileShader(GLuint); void vgl_glGetShaderiv(GLuint, GLenum, GLint *);
#define glDepthFunc vgl_glDepthFunc
#define glDepthMask vgl_glDepthMask
#define glBlendFunc vgl_glBlendFunc
#define glBlendEquation vgl_glBlendEquation
void vgl_glDepthFunc(GLenum); void vgl_glDepthMask(GLboolean); void vgl_glBlendFunc(GLenum, GLenum); void vgl_glBlendEquation(GLenum);
#ifdef B3_GLPERF      /* DIAG: time spent in each GL call of the drawing path (vgl_gles.c logs "GLPERF" every 5 s) */
unsigned long long vgl_t_ahora(void); void vgl_t_suma(int i, unsigned long long t0);
#define GLT_(i, x) ({ unsigned long long t_ = vgl_t_ahora(); x; vgl_t_suma(i, t_); })
#undef glDrawElements
#undef glDrawArrays
#undef glUseProgram
#undef glBindFramebuffer
#undef glEnable
#undef glDisable
#undef glGetIntegerv
#undef glTexImage2D
#undef glClear
#define glDrawElements(...) GLT_(0, vgl_glDrawElements(__VA_ARGS__))
#define glDrawArrays(...) GLT_(1, vgl_glDrawArrays(__VA_ARGS__))
#define glUniform4fv(...) GLT_(2, glUniform4fv(__VA_ARGS__))
#define glVertexAttribPointer(...) GLT_(3, glVertexAttribPointer(__VA_ARGS__))
#define glBindTexture(...) GLT_(4, glBindTexture(__VA_ARGS__))
#define glTexImage2D(...) GLT_(5, vgl_glTexImage2D(__VA_ARGS__))
#define glBufferData(...) GLT_(6, glBufferData(__VA_ARGS__))
#define glUseProgram(...) GLT_(7, vgl_glUseProgram(__VA_ARGS__))
#define glBindFramebuffer(...) GLT_(8, vgl_glBindFramebuffer(__VA_ARGS__))
#define glEnable(...) GLT_(9, vgl_glEnable(__VA_ARGS__))
#define glDisable(...) GLT_(10, vgl_glDisable(__VA_ARGS__))
#undef glBlendFunc
#define glBlendFunc(...) GLT_(11, vgl_glBlendFunc(__VA_ARGS__))
#define glTexParameteri(...) GLT_(12, glTexParameteri(__VA_ARGS__))
#define glActiveTexture(...) GLT_(13, glActiveTexture(__VA_ARGS__))
#define glBindBuffer(...) GLT_(14, glBindBuffer(__VA_ARGS__))
#define glEnableVertexAttribArray(...) GLT_(15, glEnableVertexAttribArray(__VA_ARGS__))
#define glDisableVertexAttribArray(...) GLT_(15, glDisableVertexAttribArray(__VA_ARGS__))
#define glGetIntegerv(...) GLT_(16, vgl_glGetIntegerv(__VA_ARGS__))
#define glScissor(...) GLT_(17, glScissor(__VA_ARGS__))
#define glViewport(...) GLT_(17, glViewport(__VA_ARGS__))
#undef glDepthFunc
#define glDepthFunc(...) GLT_(18, vgl_glDepthFunc(__VA_ARGS__))
#undef glDepthMask
#define glDepthMask(...) GLT_(18, vgl_glDepthMask(__VA_ARGS__))
#define glClear(...) GLT_(19, vgl_glClear(__VA_ARGS__))
#define glTexSubImage2D(...) GLT_(20, glTexSubImage2D(__VA_ARGS__))
#define glUniform1i(...) GLT_(21, glUniform1i(__VA_ARGS__))
#undef glBlendEquation
#define glBlendEquation(...) GLT_(11, vgl_glBlendEquation(__VA_ARGS__))
#define glCullFace(...) GLT_(22, glCullFace(__VA_ARGS__))
#define glFrontFace(...) GLT_(22, glFrontFace(__VA_ARGS__))
#define glColorMask(...) GLT_(23, glColorMask(__VA_ARGS__))
#define glStencilFunc(...) GLT_(23, glStencilFunc(__VA_ARGS__))
#define glStencilOp(...) GLT_(23, glStencilOp(__VA_ARGS__))
#define glUniformMatrix4fv(...) GLT_(2, glUniformMatrix4fv(__VA_ARGS__))
#define glUniform1f(...) GLT_(21, glUniform1f(__VA_ARGS__))
#define glVertexAttrib4f(...) GLT_(3, glVertexAttrib4f(__VA_ARGS__))
#define glVertexAttrib4fv(...) GLT_(3, glVertexAttrib4fv(__VA_ARGS__))
#define glGenBuffers(...) GLT_(6, vgl_glGenBuffers(__VA_ARGS__))
#define glDeleteBuffers(...) GLT_(6, glDeleteBuffers(__VA_ARGS__))
#define glFinish(...) GLT_(24, glFinish(__VA_ARGS__))
#define glFlush(...) GLT_(24, glFlush(__VA_ARGS__))
#define glReadPixels(...) GLT_(24, glReadPixels(__VA_ARGS__))
#define glGetError(...) ({ unsigned long long t_ = vgl_t_ahora(); GLenum r_ = glGetError(); vgl_t_suma(25, t_); r_; })
#define vglSwapBuffers(...) GLT_(26, vglSwapBuffers(__VA_ARGS__))
#endif
#endif
#if defined(B3_GLHILO_REC) && !defined(VGL_GLES_IMPL)
#include "glhilo.h"      /* nv2a.c: GL calls into the GL thread's queue (glhilo.c) */
#endif
#endif
