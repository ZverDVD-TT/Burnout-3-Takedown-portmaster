/* vkgl.h — R36S Vulkan backend (vkgl.c): the GL functions the GL thread replays, on Vulkan. Generated from vkgl.c. */
#ifndef VKGL_H
#define VKGL_H
#include <GLES2/gl2.h>
#ifdef __cplusplus
extern "C" {
#endif
void vk_glGenTextures(GLsizei n, GLuint *r);
void vk_glGenBuffers(GLsizei n, GLuint *r);
void vk_glGenFramebuffers(GLsizei n, GLuint *r);
void vk_glGenRenderbuffers(GLsizei n, GLuint *r);
GLuint vk_glCreateShader(GLenum t);
GLuint vk_glCreateProgram(void);
void vk_glDeleteShader(GLuint s);
void vk_glDeleteTextures(GLsizei n, const GLuint *ids);
void vk_glDeleteBuffers(GLsizei n, const GLuint *ids);
void vk_glActiveTexture(GLenum u);
void vk_glBindTexture(GLenum t, GLuint id);
void vk_glTexParameteri(GLenum t, GLenum p, GLint v);
void vk_glPixelStorei(GLenum p, GLint v);
void vk_glTexImage2D(GLenum t, GLint lv, GLint ifmt, GLsizei w, GLsizei h, GLint b, GLenum fmt, GLenum tipo, const void *pix);
void vk_glBindBuffer(GLenum t, GLuint id);
void vk_glBufferData(GLenum t, GLsizeiptr n, const void *d, GLenum uso);
void vk_glBindFramebuffer(GLenum t, GLuint id);
void vk_glBindRenderbuffer(GLenum t, GLuint id);
void vk_glRenderbufferStorage(GLenum t, GLenum f, GLsizei w, GLsizei h);
void vk_glFramebufferTexture2D(GLenum t, GLenum att, GLenum tt, GLuint id, GLint lv);
void vk_glFramebufferRenderbuffer(GLenum t, GLenum att, GLenum rt, GLuint id);
GLenum vk_glCheckFramebufferStatus(GLenum t);
void vk_glEnable(GLenum c);
void vk_glDisable(GLenum c);
void vk_glBlendFunc(GLenum s, GLenum d);
void vk_glBlendEquation(GLenum e);
void vk_glDepthFunc(GLenum f);
void vk_glDepthMask(GLboolean m);
void vk_glCullFace(GLenum f);
void vk_glFrontFace(GLenum f);
void vk_glViewport(GLint x, GLint y, GLsizei w, GLsizei h);
void vk_glScissor(GLint x, GLint y, GLsizei w, GLsizei h);
void vk_glClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a);
void vk_glEnableVertexAttribArray(GLuint i);
void vk_glDisableVertexAttribArray(GLuint i);
void vk_glVertexAttribPointer(GLuint i, GLint size, GLenum type, GLboolean norm, GLsizei stride, const void *p);
void vk_glVertexAttrib4f(GLuint i, GLfloat x, GLfloat y, GLfloat z, GLfloat w);
void vk_glVertexAttrib4fv(GLuint i, const GLfloat *v);
void vk_glClear(GLbitfield m);
void vk_glMatrixMode(GLenum m);
void vk_glLoadIdentity(void);
void vk_glPushMatrix(void);
void vk_glPopMatrix(void);
void vk_glOrthof(GLfloat l, GLfloat r, GLfloat b, GLfloat t, GLfloat n, GLfloat f);
void vk_glEnableClientState(GLenum e);
void vk_glDisableClientState(GLenum e);
void vk_glVertexPointer(GLint s, GLenum t, GLsizei st, const void *p);
void vk_glColorPointer(GLint s, GLenum t, GLsizei st, const void *p);
void vk_glTexCoordPointer(GLint s, GLenum t, GLsizei st, const void *p);
void vk_glShaderSource(GLuint s, GLsizei n, const GLchar *const *str, const GLint *len);
void vk_glCompileShader(GLuint s);
void vk_glAttachShader(GLuint p, GLuint s);
void vk_glBindAttribLocation(GLuint p, GLuint i, const GLchar *nom);
void vk_glLinkProgram(GLuint id);
void vk_glUseProgram(GLuint p);
void vk_glGetProgramiv(GLuint p, GLenum e, GLint *v);
void vk_glGetShaderiv(GLuint s, GLenum e, GLint *v);
void vk_glGetShaderInfoLog(GLuint s, GLsizei n, GLsizei *l, GLchar *b);
void vk_glGetProgramInfoLog(GLuint p, GLsizei n, GLsizei *l, GLchar *b);
GLint vk_glGetUniformLocation(GLuint id, const GLchar *nm);
void vk_glUniform4fv(GLint l, GLsizei n, const GLfloat *v);
void vk_glUniform1f(GLint l, GLfloat x);
void vk_glUniform1i(GLint l, GLint x);
void vk_glDrawArrays(GLenum m, GLint f, GLsizei n);
void vk_glDrawElements(GLenum m, GLsizei n, GLenum t, const GLvoid *p);
void vk_glGetIntegerv(GLenum e, GLint *v);
void vk_glReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum t, void *d);
void vk_glFinish(void);
void vk_vgl_copiar_pantalla(GLuint dst_fbo, int x0, int y0, int x1, int y1, int dw, int dh);
void vk_vglSwapBuffers(GLboolean x);
void vk_vglWaitVblankStart(GLboolean b);
void vk_vglUseTripleBuffering(GLboolean b);
void vk_vglSetupGarbageCollector(int a, int b);
GLboolean vk_vglInitWithCustomSizes(int a, int w, int h, int c, int d, int e, int f, int g);
int vk_activo(void);
void vk_vgl_copiar_pantalla(GLuint dst_fbo, int x0, int y0, int x1, int y1, int dw, int dh);
#ifdef __cplusplus
}
#endif
#endif
