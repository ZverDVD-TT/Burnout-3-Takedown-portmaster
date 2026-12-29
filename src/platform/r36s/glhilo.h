/* glhilo.h — R36S: the GL calls of the drawing code (nv2a.c and its .inc files) go to a queue that a dedicated GL thread replays
 * (glhilo.c), so the NV2A emulation and the Mali driver run on two cores. Included at the end of vitaGL.h when B3_GLHILO_REC is
 * defined (only nv2a.c is built with it). B3_GLHILO=0 at run time sends every call straight to GL, as before. */
#ifndef GLHILO_H
#define GLHILO_H
#ifdef __cplusplus
extern "C" {
#endif
int gh_activo(void);
void gh_glDisable(GLenum); void gh_glEnable(GLenum);
void gh_glBindBuffer(GLenum, GLuint); void gh_glTexParameteri(GLenum, GLenum, GLint); void gh_glBindTexture(GLenum, GLuint);
void gh_glBindFramebuffer(GLenum, GLuint); void gh_glMatrixMode(GLenum); void gh_glEnableClientState(GLenum); void gh_glDisableClientState(GLenum);
void gh_glDepthMask(GLboolean); void gh_glViewport(GLint, GLint, GLsizei, GLsizei); void gh_glClearColor(GLfloat, GLfloat, GLfloat, GLfloat);
void gh_glActiveTexture(GLenum); void gh_glUseProgram(GLuint); void gh_glLoadIdentity(void); void gh_glUniform1f(GLint, GLfloat);
void gh_glDisableVertexAttribArray(GLuint); void gh_glEnableVertexAttribArray(GLuint); void gh_glUniform1i(GLint, GLint);
void gh_glScissor(GLint, GLint, GLsizei, GLsizei); void gh_glPushMatrix(void); void gh_glPopMatrix(void); void gh_glBlendFunc(GLenum, GLenum);
void gh_glOrthof(GLfloat, GLfloat, GLfloat, GLfloat, GLfloat, GLfloat); void gh_glFrontFace(GLenum);
void gh_glFramebufferTexture2D(GLenum, GLenum, GLenum, GLuint, GLint); void gh_glFramebufferRenderbuffer(GLenum, GLenum, GLenum, GLuint);
void gh_glDepthFunc(GLenum); void gh_glCullFace(GLenum); void gh_glBlendEquation(GLenum); void gh_glBindRenderbuffer(GLenum, GLuint);
void gh_glRenderbufferStorage(GLenum, GLenum, GLsizei, GLsizei); void gh_glPixelStorei(GLenum, GLint); void gh_glAttachShader(GLuint, GLuint);
void gh_glLinkProgram(GLuint); void gh_glBindAttribLocation(GLuint, GLuint, const GLchar *); void gh_glCompileShader(GLuint); void gh_glDeleteShader(GLuint); void gh_glClear(GLbitfield);
void gh_glVertexAttrib4f(GLuint, GLfloat, GLfloat, GLfloat, GLfloat); void gh_glVertexAttrib4fv(GLuint, const GLfloat *);
void gh_glUniform4fv(GLint, GLsizei, const GLfloat *); void gh_glDeleteBuffers(GLsizei, const GLuint *); void gh_glDeleteTextures(GLsizei, const GLuint *);
void gh_glBufferData(GLenum, GLsizeiptr, const void *, GLenum);
void gh_glTexImage2D(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
void gh_glShaderSource(GLuint, GLsizei, const GLchar *const *, const GLint *);
void gh_glVertexAttribPointer(GLuint, GLint, GLenum, GLboolean, GLsizei, const void *);
void gh_glVertexPointer(GLint, GLenum, GLsizei, const void *); void gh_glTexCoordPointer(GLint, GLenum, GLsizei, const void *); void gh_glColorPointer(GLint, GLenum, GLsizei, const void *);
void gh_glDrawElements(GLenum, GLsizei, GLenum, const GLvoid *); void gh_glDrawArrays(GLenum, GLint, GLsizei);
GLint gh_glGetUniformLocation(GLuint, const GLchar *); void gh_glGetProgramiv(GLuint, GLenum, GLint *); void gh_glGetShaderiv(GLuint, GLenum, GLint *);
int gh_prog_finalizar(GLuint prog, const char *const *names, GLint *locs, int nlocs, int bind_tx);
void gh_vgl_invalidar_fb(int tiene_stencil);
void gh_blit_rt(GLuint src_fbo, int sw, int sh, int dx0, int dy0, int dx1, int dy1);
void gh_glGetShaderInfoLog(GLuint, GLsizei, GLsizei *, GLchar *); void gh_glGetProgramInfoLog(GLuint, GLsizei, GLsizei *, GLchar *);
GLuint gh_glCreateProgram(void); GLuint gh_glCreateShader(GLenum);
void gh_glGenTextures(GLsizei, GLuint *); void gh_glGenBuffers(GLsizei, GLuint *); void gh_glGenFramebuffers(GLsizei, GLuint *); void gh_glGenRenderbuffers(GLsizei, GLuint *);
GLenum gh_glCheckFramebufferStatus(GLenum); void gh_glGetIntegerv(GLenum, GLint *);
void gh_glReadPixels(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *); void gh_glFinish(void);
GLboolean gh_vglInitWithCustomSizes(int, int, int, int, int, int, int, int); void gh_vglSwapBuffers(GLboolean);
void gh_vglWaitVblankStart(GLboolean); void gh_vglUseTripleBuffering(GLboolean); void gh_vglSetupGarbageCollector(int, int); int gh_vglSwapResolution(int, int);
#ifdef __cplusplus
}
#endif
#define GH_(f) gh_##f
#undef glDisable
#define glDisable gh_glDisable
#undef glEnable
#define glEnable gh_glEnable
#define glBindBuffer gh_glBindBuffer
#define glTexParameteri gh_glTexParameteri
#define glBindTexture gh_glBindTexture
#undef glBindFramebuffer
#define glBindFramebuffer gh_glBindFramebuffer
#define glMatrixMode gh_glMatrixMode
#define glEnableClientState gh_glEnableClientState
#define glDisableClientState gh_glDisableClientState
#undef glDepthMask
#define glDepthMask gh_glDepthMask
#define glViewport gh_glViewport
#define glClearColor gh_glClearColor
#define glActiveTexture gh_glActiveTexture
#undef glUseProgram
#define glUseProgram gh_glUseProgram
#define glLoadIdentity gh_glLoadIdentity
#define glUniform1f gh_glUniform1f
#define glDisableVertexAttribArray gh_glDisableVertexAttribArray
#define glEnableVertexAttribArray gh_glEnableVertexAttribArray
#define glUniform1i gh_glUniform1i
#define glScissor gh_glScissor
#define glPushMatrix gh_glPushMatrix
#define glPopMatrix gh_glPopMatrix
#undef glBlendFunc
#define glBlendFunc gh_glBlendFunc
#define glOrthof gh_glOrthof
#define glFrontFace gh_glFrontFace
#define glFramebufferTexture2D gh_glFramebufferTexture2D
#define glFramebufferRenderbuffer gh_glFramebufferRenderbuffer
#undef glDepthFunc
#define glDepthFunc gh_glDepthFunc
#define glCullFace gh_glCullFace
#undef glBlendEquation
#define glBlendEquation gh_glBlendEquation
#define glBindRenderbuffer gh_glBindRenderbuffer
#undef glRenderbufferStorage
#define glRenderbufferStorage gh_glRenderbufferStorage
#define glPixelStorei gh_glPixelStorei
#define glAttachShader gh_glAttachShader
#undef glBindAttribLocation
#define glBindAttribLocation gh_glBindAttribLocation
#undef glLinkProgram
#define glLinkProgram gh_glLinkProgram
#undef glCompileShader
#define glCompileShader gh_glCompileShader
#define glDeleteShader gh_glDeleteShader
#undef glClear
#define glClear gh_glClear
#define glVertexAttrib4f gh_glVertexAttrib4f
#define glVertexAttrib4fv gh_glVertexAttrib4fv
#define glUniform4fv gh_glUniform4fv
#define glDeleteBuffers gh_glDeleteBuffers
#define glDeleteTextures gh_glDeleteTextures
#define glBufferData gh_glBufferData
#undef glTexImage2D
#define glTexImage2D gh_glTexImage2D
#undef glShaderSource
#define glShaderSource gh_glShaderSource
#define glVertexAttribPointer gh_glVertexAttribPointer
#define glVertexPointer gh_glVertexPointer
#define glTexCoordPointer gh_glTexCoordPointer
#define glColorPointer gh_glColorPointer
#undef glDrawElements
#define glDrawElements gh_glDrawElements
#undef glDrawArrays
#define glDrawArrays gh_glDrawArrays
#define glGetUniformLocation gh_glGetUniformLocation
#define glGetProgramiv gh_glGetProgramiv
#undef glGetShaderiv
#define glGetShaderiv gh_glGetShaderiv
#define glGetShaderInfoLog gh_glGetShaderInfoLog
#define glGetProgramInfoLog gh_glGetProgramInfoLog
#define glCreateProgram gh_glCreateProgram
#undef glCreateShader
#define glCreateShader gh_glCreateShader
#define glGenTextures gh_glGenTextures
#undef glGenBuffers
#define glGenBuffers gh_glGenBuffers
#define glGenFramebuffers gh_glGenFramebuffers
#define glGenRenderbuffers gh_glGenRenderbuffers
#define glCheckFramebufferStatus gh_glCheckFramebufferStatus
#undef glGetIntegerv
#define glGetIntegerv gh_glGetIntegerv
#define glReadPixels gh_glReadPixels
#define glFinish gh_glFinish
#define vglInitWithCustomSizes gh_vglInitWithCustomSizes
#define vglSwapBuffers gh_vglSwapBuffers
#define vglWaitVblankStart gh_vglWaitVblankStart
#define vglUseTripleBuffering gh_vglUseTripleBuffering
#define vglSetupGarbageCollector gh_vglSetupGarbageCollector
#define vglSwapResolution gh_vglSwapResolution
#endif
