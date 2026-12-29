/* glhilo.c — R36S: a dedicated GL thread. The drawing code (nv2a.c, built with B3_GLHILO_REC: see glhilo.h) records its GL calls
 * into a ring; this thread replays them with the real calls (vgl_gles.c and GLES). The NV2A emulation and the Mali driver then
 * run on two cores instead of one. Calls that return something (create, generate names, queries) wait for the GL thread.
 * Client-memory arrays (vertices and indices the emulation reuses at once) and every buffer the call reads (uniforms, uploads,
 * shader source) are copied into the same command, so a command never points at memory the recorder may change.
 * The recorder may run at most one frame (vglSwapBuffers) ahead of the GL thread. B3_GLHILO=0: everything straight to GL. */
#include "vitaGL.h"
#include <SDL.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
extern void boot_log(const char *, ...);

/* ---------------------------------------------------------------- ring */
#define GH_TAM (64u << 20)
static uint8_t *gh_buf;
static volatile uint32_t gh_w, gh_r;                 /* writer / reader offsets (bytes) */
static volatile unsigned gh_fr_env, gh_fr_hecho;     /* frames recorded / replayed */
static volatile int gh_dormido;
static pthread_mutex_t gh_mx = PTHREAD_MUTEX_INITIALIZER, gh_rec_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t gh_cv = PTHREAD_COND_INITIALIZER;
static int gh_on = -1;
static pthread_t gh_th;
static unsigned long long gh_esp_us, gh_esp_n;       /* recorder time spent waiting for the GL thread */

typedef struct { uint32_t op, len; } gh_cab;         /* len: whole command, 8-aligned */
enum { OP_WRAP = 1, OP_V1, OP_V2, OP_V3, OP_V4, OP_V5, OP_F1, OP_F4, OP_F6, OP_I1F, OP_I2, OP_I1, OP_I4F, OP_UNI4, OP_ATR4FV,
       OP_DELBUF, OP_DELTEX, OP_BUFDATA, OP_TEXIMG, OP_SHSRC, OP_ATRPTR, OP_DIBUJO, OP_SYNC, OP_SWAP, OP_BINDATTR };

/* function numbers for the generic value commands */
enum { F_DISABLE, F_ENABLE, F_BINDBUF, F_TEXPARI, F_BINDTEX, F_BINDFB, F_MATMODE, F_ENCS, F_DISCS, F_DEPTHMASK, F_VIEWPORT, F_CLEARCOLOR,
       F_ACTTEX, F_USEPROG, F_LOADID, F_UNI1F, F_DISVA, F_ENVA, F_UNI1I, F_SCISSOR, F_PUSHM, F_POPM, F_BLENDFUNC, F_ORTHO, F_FRONTFACE,
       F_FBTEX, F_FBRB, F_DEPTHFUNC, F_CULLFACE, F_BLENDEQ, F_BINDRB, F_RBSTORAGE, F_PIXSTORE, F_ATTACH, F_LINK, F_COMPILE, F_DELSH,
       F_CLEAR, F_ATR4F, F_VBLANK, F_TRIPLE, F_GC, F_COPYSCR, F_AREA, F_INVFB, F_BLITRT };

int gh_activo(void)
{
    if (gh_on < 0) { const char *e = getenv("B3_GLHILO"); gh_on = !(e && e[0] == '0') || vk_activo(); }
    return gh_on;
}

static void gh_hilo_arrancar(void);
static inline uint32_t gh_libre(uint32_t w, uint32_t r) { return r > w ? r - w : GH_TAM - w + r; }
static void gh_esperar_hueco(uint32_t n)
{   /* until n contiguous bytes are free at gh_w (wrapping when the end is too close) */
    unsigned long long t0 = 0; int it = 0;
    for (;;) {
        uint32_t w = gh_w, r = __atomic_load_n(&gh_r, __ATOMIC_ACQUIRE);
        if (w + n + 8u <= GH_TAM) { if (gh_libre(w, r) > n + 8u) break; }
        else if (r <= w && r > n + 8u) {      /* room at the start: a WRAP marker sends the reader there */
            gh_cab *c = (gh_cab *)(gh_buf + w); c->op = OP_WRAP; c->len = 0;
            __atomic_store_n(&gh_w, 0u, __ATOMIC_SEQ_CST); continue;
        }
        if (!t0) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); t0 = (unsigned long long)ts.tv_sec * 1000000ull + ts.tv_nsec / 1000; }
        if (__atomic_load_n(&gh_dormido, __ATOMIC_SEQ_CST)) { pthread_mutex_lock(&gh_mx); pthread_cond_signal(&gh_cv); pthread_mutex_unlock(&gh_mx); }
        if (++it < 64) sched_yield(); else usleep(50);
    }
    if (t0) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); gh_esp_us += (unsigned long long)ts.tv_sec * 1000000ull + ts.tv_nsec / 1000 - t0; gh_esp_n++; }
}
static void *gh_reservar(uint32_t op, uint32_t n)
{   /* n = payload bytes; returns the payload; gh_publicar() makes it visible */
    uint32_t len = (uint32_t)((sizeof(gh_cab) + n + 7u) & ~7u); gh_cab *c;
    if (!gh_buf) gh_hilo_arrancar();
    gh_esperar_hueco(len);
    c = (gh_cab *)(gh_buf + gh_w); c->op = op; c->len = len;
    return c + 1;
}
static void gh_publicar(void)
{
    gh_cab *c = (gh_cab *)(gh_buf + gh_w);
    __atomic_store_n(&gh_w, gh_w + c->len, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&gh_dormido, __ATOMIC_SEQ_CST)) { pthread_mutex_lock(&gh_mx); pthread_cond_signal(&gh_cv); pthread_mutex_unlock(&gh_mx); }
}

/* ---------------------------------------------------------------- recorder state (what the replay needs to copy client arrays) */
typedef struct { int en, cliente; GLint size; GLenum type; GLboolean norm; GLsizei stride; const uint8_t *ptr; } gh_atr_t;
static gh_atr_t gh_atr[16], gh_ff[3];      /* generic attributes; fixed-function vertex / colour / texcoord (vgl_gles.c emulation) */
static GLuint gh_abuf, gh_ebuf, gh_prog, gh_fb; static GLint gh_vp[4];

/* ---------------------------------------------------------------- value commands */
typedef struct { uint32_t f; uint32_t a[6]; float x[6]; } gh_val;
static void gh_val_env(uint32_t f, const uint32_t *a, int na, const float *x, int nx)
{
    gh_val *v = (gh_val *)gh_reservar(OP_V1, sizeof(gh_val)); int i;
    v->f = f; for (i = 0; i < na; i++) v->a[i] = a[i]; for (i = 0; i < nx; i++) v->x[i] = x[i];
    gh_publicar();
}
#define GH_LOCK() pthread_mutex_lock(&gh_rec_mx)
#define GH_UNLOCK() pthread_mutex_unlock(&gh_rec_mx)
#define GHV(f, ...) do { uint32_t a_[6] = { __VA_ARGS__ }; GH_LOCK(); gh_val_env(f, a_, 6, 0, 0); GH_UNLOCK(); } while (0)
#define GHF(f, n, ...) do { float x_[6] = { __VA_ARGS__ }; uint32_t a_[6] = { 0 }; GH_LOCK(); gh_val_env(f, a_, 0, x_, n); GH_UNLOCK(); } while (0)

void gh_glDisable(GLenum e) { if (!gh_activo()) { glDisable(e); return; } GHV(F_DISABLE, e); }
void gh_glEnable(GLenum e) { if (!gh_activo()) { glEnable(e); return; } GHV(F_ENABLE, e); }
void gh_glBindBuffer(GLenum t, GLuint b) { if (!gh_activo()) { glBindBuffer(t, b); return; } if (t == GL_ARRAY_BUFFER) gh_abuf = b; else if (t == GL_ELEMENT_ARRAY_BUFFER) gh_ebuf = b; GHV(F_BINDBUF, t, b); }
void gh_glTexParameteri(GLenum t, GLenum p, GLint v) { if (!gh_activo()) { glTexParameteri(t, p, v); return; } GHV(F_TEXPARI, t, p, (uint32_t)v); }
void gh_glBindTexture(GLenum t, GLuint id) { if (!gh_activo()) { glBindTexture(t, id); return; } GHV(F_BINDTEX, t, id); }
void gh_glBindFramebuffer(GLenum t, GLuint id) { if (!gh_activo()) { glBindFramebuffer(t, id); return; } gh_fb = id; GHV(F_BINDFB, t, id); }
void gh_glMatrixMode(GLenum m) { if (!gh_activo()) { glMatrixMode(m); return; } GHV(F_MATMODE, m); }
static int gh_ff_idx(GLenum e) { return e == GL_VERTEX_ARRAY ? 0 : e == GL_COLOR_ARRAY ? 1 : e == GL_TEXTURE_COORD_ARRAY ? 2 : -1; }
void gh_glEnableClientState(GLenum e) { int i; if (!gh_activo()) { glEnableClientState(e); return; } if ((i = gh_ff_idx(e)) >= 0) gh_ff[i].en = 1; GHV(F_ENCS, e); }
void gh_glDisableClientState(GLenum e) { int i; if (!gh_activo()) { glDisableClientState(e); return; } if ((i = gh_ff_idx(e)) >= 0) gh_ff[i].en = 0; GHV(F_DISCS, e); }
void gh_glDepthMask(GLboolean m) { if (!gh_activo()) { glDepthMask(m); return; } GHV(F_DEPTHMASK, m); }
void gh_glViewport(GLint x, GLint y, GLsizei w, GLsizei h) { if (!gh_activo()) { glViewport(x, y, w, h); return; } gh_vp[0] = x; gh_vp[1] = y; gh_vp[2] = w; gh_vp[3] = h; GHV(F_VIEWPORT, (uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h); }
void gh_glClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { if (!gh_activo()) { glClearColor(r, g, b, a); return; } GHF(F_CLEARCOLOR, 4, r, g, b, a); }
void gh_glActiveTexture(GLenum e) { if (!gh_activo()) { glActiveTexture(e); return; } GHV(F_ACTTEX, e); }
void gh_glUseProgram(GLuint p) { if (!gh_activo()) { glUseProgram(p); return; } gh_prog = p; GHV(F_USEPROG, p); }
void gh_glLoadIdentity(void) { if (!gh_activo()) { glLoadIdentity(); return; } GHV(F_LOADID, 0); }
void gh_glUniform1f(GLint l, GLfloat x) { if (!gh_activo()) { glUniform1f(l, x); return; } { float x_[6] = { x }; uint32_t a_[6] = { (uint32_t)l }; GH_LOCK(); gh_val_env(F_UNI1F, a_, 1, x_, 1); GH_UNLOCK(); } }
void gh_glDisableVertexAttribArray(GLuint i) { if (!gh_activo()) { glDisableVertexAttribArray(i); return; } if (i < 16) gh_atr[i].en = 0; GHV(F_DISVA, i); }
void gh_glEnableVertexAttribArray(GLuint i) { if (!gh_activo()) { glEnableVertexAttribArray(i); return; } if (i < 16) gh_atr[i].en = 1; GHV(F_ENVA, i); }
void gh_glUniform1i(GLint l, GLint v) { if (!gh_activo()) { glUniform1i(l, v); return; } GHV(F_UNI1I, (uint32_t)l, (uint32_t)v); }
void gh_glScissor(GLint x, GLint y, GLsizei w, GLsizei h) { if (!gh_activo()) { glScissor(x, y, w, h); return; } GHV(F_SCISSOR, (uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h); }
void gh_glPushMatrix(void) { if (!gh_activo()) { glPushMatrix(); return; } GHV(F_PUSHM, 0); }
void gh_glPopMatrix(void) { if (!gh_activo()) { glPopMatrix(); return; } GHV(F_POPM, 0); }
void gh_glBlendFunc(GLenum s, GLenum d) { if (!gh_activo()) { glBlendFunc(s, d); return; } GHV(F_BLENDFUNC, s, d); }
void gh_glOrthof(GLfloat l, GLfloat r, GLfloat b, GLfloat t, GLfloat n, GLfloat f) { if (!gh_activo()) { glOrthof(l, r, b, t, n, f); return; } GHF(F_ORTHO, 6, l, r, b, t, n, f); }
void gh_glFrontFace(GLenum m) { if (!gh_activo()) { glFrontFace(m); return; } GHV(F_FRONTFACE, m); }
void gh_glFramebufferTexture2D(GLenum t, GLenum a, GLenum tt, GLuint tex, GLint l) { if (!gh_activo()) { glFramebufferTexture2D(t, a, tt, tex, l); return; } GHV(F_FBTEX, t, a, tt, tex, (uint32_t)l); }
void gh_glFramebufferRenderbuffer(GLenum t, GLenum a, GLenum rt, GLuint rb) { if (!gh_activo()) { glFramebufferRenderbuffer(t, a, rt, rb); return; } GHV(F_FBRB, t, a, rt, rb); }
void gh_glDepthFunc(GLenum f) { if (!gh_activo()) { glDepthFunc(f); return; } GHV(F_DEPTHFUNC, f); }
void gh_glCullFace(GLenum m) { if (!gh_activo()) { glCullFace(m); return; } GHV(F_CULLFACE, m); }
void gh_glBlendEquation(GLenum m) { if (!gh_activo()) { glBlendEquation(m); return; } GHV(F_BLENDEQ, m); }
void gh_glBindRenderbuffer(GLenum t, GLuint r) { if (!gh_activo()) { glBindRenderbuffer(t, r); return; } GHV(F_BINDRB, t, r); }
void gh_glRenderbufferStorage(GLenum t, GLenum f, GLsizei w, GLsizei h) { if (!gh_activo()) { glRenderbufferStorage(t, f, w, h); return; } GHV(F_RBSTORAGE, t, f, (uint32_t)w, (uint32_t)h); }
void gh_glPixelStorei(GLenum p, GLint v) { if (!gh_activo()) { glPixelStorei(p, v); return; } GHV(F_PIXSTORE, p, (uint32_t)v); }
void gh_glAttachShader(GLuint p, GLuint s) { if (!gh_activo()) { glAttachShader(p, s); return; } GHV(F_ATTACH, p, s); }
void gh_glLinkProgram(GLuint p) { if (!gh_activo()) { glLinkProgram(p); return; } GHV(F_LINK, p); }
void gh_glCompileShader(GLuint s) { if (!gh_activo()) { glCompileShader(s); return; } GHV(F_COMPILE, s); }
void gh_glDeleteShader(GLuint s) { if (!gh_activo()) { glDeleteShader(s); return; } GHV(F_DELSH, s); }
void gh_glClear(GLbitfield m) { if (!gh_activo()) { glClear(m); return; } GHV(F_CLEAR, m); }
void gh_glVertexAttrib4f(GLuint i, GLfloat x, GLfloat y, GLfloat z, GLfloat w) { if (!gh_activo()) { glVertexAttrib4f(i, x, y, z, w); return; } { float x_[6] = { x, y, z, w }; uint32_t a_[6] = { i }; GH_LOCK(); gh_val_env(F_ATR4F, a_, 1, x_, 4); GH_UNLOCK(); } }
void gh_vglWaitVblankStart(GLboolean b) { if (!gh_activo()) { vglWaitVblankStart(b); return; } GHV(F_VBLANK, b); }
void gh_vglUseTripleBuffering(GLboolean b) { if (!gh_activo()) { vglUseTripleBuffering(b); return; } GHV(F_TRIPLE, b); }
void gh_vglSetupGarbageCollector(int a, int b) { if (!gh_activo()) { vglSetupGarbageCollector(a, b); return; } GHV(F_GC, (uint32_t)a, (uint32_t)b); }
int gh_vglSwapResolution(int w, int h) { (void)w; (void)h; return 0; }
/* (11-dic) render scale: the area of the screen FBO this frame was drawn in, in the stream before its swap (vgl_gles.c) */
void gh_area_pantalla(int w, int h) { extern void vgl_area_pantalla(int, int); if (!gh_activo()) { vgl_area_pantalla(w, h); return; } GHV(F_AREA, (uint32_t)w, (uint32_t)h); }
void gh_copiar_pantalla(GLuint fb, int x0, int y0, int x1, int y1, int dw, int dh)
{
    extern void vgl_copiar_pantalla(GLuint, int, int, int, int, int, int);
    if (!gh_activo()) { vgl_copiar_pantalla(fb, x0, y0, x1, y1, dw, dh); return; }
    GHV(F_COPYSCR, fb, (uint32_t)x0 | (uint32_t)y0 << 16, (uint32_t)x1 | (uint32_t)y1 << 16, (uint32_t)dw | (uint32_t)dh << 16);
}
void gh_vgl_invalidar_fb(int tiene_stencil)
{
    extern void vgl_invalidar_fb(int);
    if (!gh_activo()) { vgl_invalidar_fb(tiene_stencil); return; }
    GHV(F_INVFB, (uint32_t)tiene_stencil);
}
void gh_blit_rt(GLuint src_fbo, int sw, int sh, int dx0, int dy0, int dx1, int dy1)
{
    extern void vgl_blit_rt(GLuint, int, int, int, int, int, int);
    if (!gh_activo()) { vgl_blit_rt(src_fbo, sw, sh, dx0, dy0, dx1, dy1); return; }
    GHV(F_BLITRT, src_fbo, (uint32_t)sw | (uint32_t)sh << 16, (uint32_t)dx0 | (uint32_t)dy0 << 16, (uint32_t)dx1 | (uint32_t)dy1 << 16);
}

/* ---------------------------------------------------------------- data commands */
typedef struct { GLint loc; GLsizei n; float v[]; } gh_uni;
void gh_glUniform4fv(GLint l, GLsizei n, const GLfloat *v)
{
    gh_uni *u; if (!gh_activo()) { glUniform4fv(l, n, v); return; }
    GH_LOCK(); u = (gh_uni *)gh_reservar(OP_UNI4, sizeof(gh_uni) + (uint32_t)n * 16u); u->loc = l; u->n = n; memcpy(u->v, v, (size_t)n * 16u); gh_publicar(); GH_UNLOCK();
}
typedef struct { GLuint i; float v[4]; } gh_a4;
void gh_glVertexAttrib4fv(GLuint i, const GLfloat *v)
{
    gh_a4 *a; if (!gh_activo()) { glVertexAttrib4fv(i, v); return; }
    GH_LOCK(); a = (gh_a4 *)gh_reservar(OP_ATR4FV, sizeof(gh_a4)); a->i = i; memcpy(a->v, v, 16); gh_publicar(); GH_UNLOCK();
}
typedef struct { GLsizei n; GLuint id[]; } gh_ids;
void gh_glDeleteBuffers(GLsizei n, const GLuint *ids)
{
    gh_ids *d; int i; if (!gh_activo()) { glDeleteBuffers(n, ids); return; }
    GH_LOCK(); for (i = 0; i < n; i++) { if (ids[i] == gh_abuf) gh_abuf = 0; if (ids[i] == gh_ebuf) gh_ebuf = 0; }
    d = (gh_ids *)gh_reservar(OP_DELBUF, sizeof(gh_ids) + (uint32_t)n * 4u); d->n = n; memcpy(d->id, ids, (size_t)n * 4u); gh_publicar(); GH_UNLOCK();
}
void gh_glDeleteTextures(GLsizei n, const GLuint *ids)
{
    gh_ids *d; if (!gh_activo()) { glDeleteTextures(n, ids); return; }
    GH_LOCK(); d = (gh_ids *)gh_reservar(OP_DELTEX, sizeof(gh_ids) + (uint32_t)n * 4u); d->n = n; memcpy(d->id, ids, (size_t)n * 4u); gh_publicar(); GH_UNLOCK();
}
typedef struct { GLenum t, uso; GLsizeiptr n; int hay; uint8_t d[]; } gh_bd;
void gh_glBufferData(GLenum t, GLsizeiptr n, const void *d, GLenum uso)
{
    gh_bd *b; if (!gh_activo()) { glBufferData(t, n, d, uso); return; }
    GH_LOCK(); b = (gh_bd *)gh_reservar(OP_BUFDATA, sizeof(gh_bd) + (d ? (uint32_t)n : 0u)); b->t = t; b->uso = uso; b->n = n; b->hay = d != 0; if (d) memcpy(b->d, d, (size_t)n); gh_publicar(); GH_UNLOCK();
}
typedef struct { GLenum t, fmt, tipo; GLint lv, ifmt, borde; GLsizei w, h; int hay; uint8_t d[]; } gh_ti;
void gh_glTexImage2D(GLenum t, GLint lv, GLint ifmt, GLsizei w, GLsizei h, GLint b, GLenum fmt, GLenum tipo, const void *pix)
{
    gh_ti *x; uint32_t bytes; if (!gh_activo()) { glTexImage2D(t, lv, ifmt, w, h, b, fmt, tipo, pix); return; }
    bytes = pix ? (uint32_t)w * (uint32_t)h * ((tipo == GL_UNSIGNED_BYTE && (fmt == GL_RGBA || fmt == GL_BGRA)) ? 4u : (tipo == GL_UNSIGNED_BYTE && fmt == GL_RGB) ? 3u : (tipo == GL_UNSIGNED_BYTE) ? 1u : 2u) : 0u;
    if (pix && !(tipo == GL_UNSIGNED_BYTE && (fmt == GL_RGBA || fmt == GL_BGRA))) { static int av; if (!av++) boot_log("GLHILO: glTexImage2D formato %X tipo %X: tamaño estimado", fmt, tipo); }
    GH_LOCK(); x = (gh_ti *)gh_reservar(OP_TEXIMG, sizeof(gh_ti) + bytes); x->t = t; x->lv = lv; x->ifmt = ifmt; x->w = w; x->h = h; x->borde = b; x->fmt = fmt; x->tipo = tipo; x->hay = pix != 0; if (pix) memcpy(x->d, pix, bytes); gh_publicar(); GH_UNLOCK();
}
typedef struct { GLuint s; char txt[]; } gh_ss;
void gh_glShaderSource(GLuint s, GLsizei n, const GLchar *const *str, const GLint *len)
{
    gh_ss *x; size_t l; if (!gh_activo()) { glShaderSource(s, n, str, len); return; }
    l = len && len[0] >= 0 ? (size_t)len[0] : strlen(str[0]);      /* vgl_glShaderSource uses the first string only */
    GH_LOCK(); x = (gh_ss *)gh_reservar(OP_SHSRC, sizeof(gh_ss) + (uint32_t)l + 1u); x->s = s; memcpy(x->txt, str[0], l); x->txt[l] = 0; gh_publicar(); GH_UNLOCK();
}
typedef struct { GLuint p, i; char nom[24]; } gh_ba;
void gh_glBindAttribLocation(GLuint p, GLuint i, const GLchar *nom)
{
    gh_ba *x; if (!gh_activo()) { glBindAttribLocation(p, i, nom); return; }
    GH_LOCK(); x = (gh_ba *)gh_reservar(OP_BINDATTR, sizeof(gh_ba)); x->p = p; x->i = i; strncpy(x->nom, nom, sizeof x->nom - 1); x->nom[sizeof x->nom - 1] = 0; gh_publicar(); GH_UNLOCK();
}
typedef struct { GLuint i; GLint size; GLenum type; GLboolean norm; GLsizei stride; uintptr_t off; } gh_ap;
void gh_glVertexAttribPointer(GLuint i, GLint size, GLenum type, GLboolean norm, GLsizei stride, const void *p)
{
    if (!gh_activo()) { glVertexAttribPointer(i, size, type, norm, stride, p); return; }
    if (i >= 16) return;
    GH_LOCK();
    gh_atr[i].size = size; gh_atr[i].type = type; gh_atr[i].norm = norm; gh_atr[i].stride = stride; gh_atr[i].ptr = (const uint8_t *)p;
    gh_atr[i].cliente = gh_abuf == 0;
    if (!gh_atr[i].cliente) { gh_ap *a = (gh_ap *)gh_reservar(OP_ATRPTR, sizeof(gh_ap)); a->i = i; a->size = size; a->type = type; a->norm = norm; a->stride = stride; a->off = (uintptr_t)p; gh_publicar(); }      /* buffer offset: now */
    GH_UNLOCK();      /* client memory: copied with each draw */
}
static void gh_ff_ptr(int k, GLint s, GLenum t, GLsizei st, const void *p) { gh_ff[k].size = s; gh_ff[k].type = t; gh_ff[k].stride = st; gh_ff[k].ptr = (const uint8_t *)p; gh_ff[k].cliente = 1; }
void gh_glVertexPointer(GLint s, GLenum t, GLsizei st, const void *p) { if (!gh_activo()) { glVertexPointer(s, t, st, p); return; } GH_LOCK(); gh_ff_ptr(0, s, t, st, p); GH_UNLOCK(); }
void gh_glColorPointer(GLint s, GLenum t, GLsizei st, const void *p) { if (!gh_activo()) { glColorPointer(s, t, st, p); return; } GH_LOCK(); gh_ff_ptr(1, s, t, st, p); GH_UNLOCK(); }
void gh_glTexCoordPointer(GLint s, GLenum t, GLsizei st, const void *p) { if (!gh_activo()) { glTexCoordPointer(s, t, st, p); return; } GH_LOCK(); gh_ff_ptr(2, s, t, st, p); GH_UNLOCK(); }

/* ---------------------------------------------------------------- draws: one command with the client arrays it reads */
static uint32_t gh_tam_tipo(GLenum t) { return (t == GL_FLOAT || t == GL_FIXED || t == GL_INT || t == GL_UNSIGNED_INT) ? 4u : (t == GL_SHORT || t == GL_UNSIGNED_SHORT || t == 0x140B /* HALF_FLOAT */) ? 2u : 1u; }
typedef struct { uint8_t k, ff; uint8_t pad[2]; GLint size; GLenum type; GLboolean norm; GLsizei stride; uint32_t desp; int32_t base; } gh_dat;      /* pointer = data + desp - base */
typedef struct { int elementos; GLenum modo, tipo_idx; GLint first; GLsizei n; uint32_t idx_desp; uintptr_t idx_off; int ndat; uint32_t abuf; uint32_t vmin, ibytes, vmax, rango; gh_dat d[19]; } gh_dib;
static void gh_dibujo(int elementos, GLenum modo, GLint first, GLsizei n, GLenum tipo_idx, const void *idx)
{
    gh_atr_t *lista[19]; uint8_t esff[19], kk[19]; int nl = 0, i; uint32_t vmin = 0, vmax = 0, total, isz = 0, ibytes = 0; gh_dib *c; uint8_t *p; const int ff = gh_prog == 0;
    if (n <= 0) return;
    if (ff) { for (i = 0; i < 3; i++) if (gh_ff[i].en && gh_ff[i].ptr && gh_ff[i].cliente) { lista[nl] = &gh_ff[i]; esff[nl] = 1; kk[nl++] = (uint8_t)i; } }
    else for (i = 0; i < 16; i++) if (gh_atr[i].en && gh_atr[i].cliente && gh_atr[i].ptr) { lista[nl] = &gh_atr[i]; esff[nl] = 0; kk[nl++] = (uint8_t)i; }
    if (elementos && !gh_ebuf) {      /* client indices: copied, and their range tells which vertices to copy */
        isz = tipo_idx == GL_UNSIGNED_INT ? 4u : tipo_idx == GL_UNSIGNED_SHORT ? 2u : 1u; ibytes = (uint32_t)n * isz;
        if (nl) { uint32_t lo = 0xFFFFFFFFu, hi = 0; GLsizei q;
            if (isz == 2) { const uint16_t *s = (const uint16_t *)idx; for (q = 0; q < n; q++) { if (s[q] < lo) lo = s[q]; if (s[q] > hi) hi = s[q]; } }
            else if (isz == 4) { const uint32_t *s = (const uint32_t *)idx; for (q = 0; q < n; q++) { if (s[q] < lo) lo = s[q]; if (s[q] > hi) hi = s[q]; } }
            else { const uint8_t *s = (const uint8_t *)idx; for (q = 0; q < n; q++) { if (s[q] < lo) lo = s[q]; if (s[q] > hi) hi = s[q]; } }
            vmin = lo; vmax = hi; }
    } else if (!elementos) { vmin = (uint32_t)first; vmax = (uint32_t)(first + n - 1); }
    else if (nl) {      /* index buffer + client vertices: the range is unknown here; done synchronously (rare) */
        static unsigned av; if (av++ < 5) boot_log("GLHILO: dibujo con IBO y vértices en memoria del cliente: síncrono");
        return;      /* handled by the caller (gh_dibujo_sinc) */
    }
    total = (ibytes + 7u) & ~7u;
    for (i = 0; i < nl; i++) { gh_atr_t *a = lista[i]; uint32_t el = (uint32_t)a->size * gh_tam_tipo(a->type), st = a->stride ? (uint32_t)a->stride : el; total += ((vmax - vmin) * st + el + 7u) & ~7u; }
    c = (gh_dib *)gh_reservar(OP_DIBUJO, sizeof(gh_dib) + total); p = (uint8_t *)(c + 1);
    c->elementos = elementos; c->modo = modo; c->tipo_idx = tipo_idx; c->first = first; c->n = n; c->ndat = nl; c->abuf = gh_abuf; c->vmin = vmin; c->ibytes = ibytes; c->vmax = vmax; c->rango = elementos && !gh_ebuf && nl && !ff;
    if (elementos && !gh_ebuf) { memcpy(p, idx, ibytes); c->idx_desp = 0; c->idx_off = 0; } else { c->idx_desp = 0xFFFFFFFFu; c->idx_off = (uintptr_t)idx; }
    {   uint32_t o = (ibytes + 7u) & ~7u;
        for (i = 0; i < nl; i++) { gh_atr_t *a = lista[i]; gh_dat *d = &c->d[i]; uint32_t el = (uint32_t)a->size * gh_tam_tipo(a->type), st = a->stride ? (uint32_t)a->stride : el, by = (vmax - vmin) * st + el;
            memcpy(p + o, a->ptr + (size_t)vmin * st, by);
            d->k = kk[i]; d->ff = esff[i]; d->size = a->size; d->type = a->type; d->norm = a->norm; d->stride = a->stride; d->desp = o; d->base = (int32_t)(vmin * st);
            o += (by + 7u) & ~7u; } }
    gh_publicar();
}
typedef struct { volatile int hecho; int tipo; uintptr_t a[10]; intptr_t r; } gh_sinc;
static void gh_sinc_enviar(gh_sinc *s)
{   /* the command carries a pointer to s (on the recorder's stack): the GL thread runs it and sets s->hecho */
    gh_sinc **x = (gh_sinc **)gh_reservar(OP_SYNC, sizeof(gh_sinc *)); unsigned it = 0; struct timespec ts; unsigned long long t0;
    *x = s; s->hecho = 0; gh_publicar();
    clock_gettime(CLOCK_MONOTONIC, &ts); t0 = (unsigned long long)ts.tv_sec * 1000000ull + ts.tv_nsec / 1000;
    while (!__atomic_load_n(&s->hecho, __ATOMIC_ACQUIRE)) { if (++it < 200) sched_yield(); else usleep(30); }
    clock_gettime(CLOCK_MONOTONIC, &ts); gh_esp_us += (unsigned long long)ts.tv_sec * 1000000ull + ts.tv_nsec / 1000 - t0; gh_esp_n++;
}
enum { S_DIBE, S_DIBA, S_UNILOC, S_PROGIV, S_SHIV, S_SHLOG, S_PROGLOG, S_CREAPROG, S_CREASH, S_GENTEX, S_GENBUF, S_GENFB, S_GENRB, S_FBSTATUS, S_GETINT, S_READPIX, S_FINISH, S_INIT, S_PROGFIN };
static intptr_t gh_sinc_llamar(int tipo, uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3, uintptr_t a4, uintptr_t a5, uintptr_t a6, uintptr_t a7)
{
    gh_sinc s; s.tipo = tipo; s.a[0] = a0; s.a[1] = a1; s.a[2] = a2; s.a[3] = a3; s.a[4] = a4; s.a[5] = a5; s.a[6] = a6; s.a[7] = a7; s.r = 0;
    GH_LOCK(); gh_sinc_enviar(&s); GH_UNLOCK();
    return s.r;
}
void gh_glDrawElements(GLenum m, GLsizei n, GLenum t, const GLvoid *p)
{
    int i, cli = 0;
    if (!gh_activo()) { glDrawElements(m, n, t, p); return; }
    if (gh_ebuf) { if (gh_prog == 0) { for (i = 0; i < 3; i++) if (gh_ff[i].en && gh_ff[i].ptr) cli = 1; } else for (i = 0; i < 16; i++) if (gh_atr[i].en && gh_atr[i].cliente && gh_atr[i].ptr) cli = 1; }
    if (cli) { gh_sinc_llamar(S_DIBE, m, (uintptr_t)n, t, (uintptr_t)p, 0, 0, 0, 0); return; }      /* the GL thread reads the client memory while we wait */
    GH_LOCK(); gh_dibujo(1, m, 0, n, t, p); GH_UNLOCK();
}
void gh_glDrawArrays(GLenum m, GLint f, GLsizei n) { if (!gh_activo()) { glDrawArrays(m, f, n); return; } GH_LOCK(); gh_dibujo(0, m, f, n, 0, 0); GH_UNLOCK(); }

/* ---------------------------------------------------------------- synchronous calls */
GLint gh_glGetUniformLocation(GLuint p, const GLchar *nm) { if (!gh_activo()) return glGetUniformLocation(p, nm); return (GLint)gh_sinc_llamar(S_UNILOC, p, (uintptr_t)nm, 0, 0, 0, 0, 0, 0); }
void gh_glGetProgramiv(GLuint p, GLenum e, GLint *v) { if (!gh_activo()) { glGetProgramiv(p, e, v); return; } gh_sinc_llamar(S_PROGIV, p, e, (uintptr_t)v, 0, 0, 0, 0, 0); }
void gh_glGetShaderiv(GLuint s, GLenum e, GLint *v) { if (!gh_activo()) { glGetShaderiv(s, e, v); return; } gh_sinc_llamar(S_SHIV, s, e, (uintptr_t)v, 0, 0, 0, 0, 0); }
void gh_glGetShaderInfoLog(GLuint s, GLsizei n, GLsizei *l, GLchar *b) { if (!gh_activo()) { glGetShaderInfoLog(s, n, l, b); return; } gh_sinc_llamar(S_SHLOG, s, (uintptr_t)n, (uintptr_t)l, (uintptr_t)b, 0, 0, 0, 0); }
void gh_glGetProgramInfoLog(GLuint p, GLsizei n, GLsizei *l, GLchar *b) { if (!gh_activo()) { glGetProgramInfoLog(p, n, l, b); return; } gh_sinc_llamar(S_PROGLOG, p, (uintptr_t)n, (uintptr_t)l, (uintptr_t)b, 0, 0, 0, 0); }
GLuint gh_glCreateProgram(void) { if (!gh_activo()) return glCreateProgram(); return (GLuint)gh_sinc_llamar(S_CREAPROG, 0, 0, 0, 0, 0, 0, 0, 0); }
GLuint gh_glCreateShader(GLenum t) { if (!gh_activo()) return glCreateShader(t); return (GLuint)gh_sinc_llamar(S_CREASH, t, 0, 0, 0, 0, 0, 0, 0); }
/* Batch GL_LINK_STATUS + N uniform queries + tx0..tx3 sampler binding into 1 OP_SYNC.
 * Off switch: B3_SIN_UNILOC_LOTE=1 */
void gh_glGetIntegerv(GLenum p, GLint *v);
void gh_glUseProgram(GLuint p);
void gh_glUniform1i(GLint l, GLint v);
int gh_prog_finalizar(GLuint prog, const char *const *names, GLint *locs, int nlocs, int bind_tx)
{
    static int off_ = -1;
    if (off_ < 0) off_ = getenv("B3_SIN_UNILOC_LOTE") != 0;
    if (off_ || !gh_activo()) {
        GLint ok = 0; int i;
        gh_glGetProgramiv(prog, GL_LINK_STATUS, &ok);
        if (!ok) return 0;
        for (i = 0; i < nlocs; i++) locs[i] = gh_glGetUniformLocation(prog, names[i]);
        if (bind_tx) {
            char nm[4] = "tx0"; GLint prev = 0;
            gh_glGetIntegerv(GL_CURRENT_PROGRAM, &prev);
            gh_glUseProgram(prog);
            for (i = 0; i < 4; i++) { GLint l; nm[2] = (char)('0' + i); l = gh_glGetUniformLocation(prog, nm); if (l >= 0) gh_glUniform1i(l, i); }
            gh_glUseProgram((GLuint)prev);
        }
        return 1;
    }
    return (int)gh_sinc_llamar(S_PROGFIN, prog, (uintptr_t)names, (uintptr_t)locs, (uintptr_t)nlocs, (uintptr_t)bind_tx, 0, 0, 0);
}
/* Pre-allocate GL buffer/texture IDs in batches of 64 so single-ID warmup calls
 * do not stall the translation thread with a full OP_SYNC drain every time.
 * Off switch: B3_SIN_POOL_GL=1 */
#define GH_POOL_N 64
static int gh_pool_on = -1;
static pthread_mutex_t gh_pool_mx = PTHREAD_MUTEX_INITIALIZER;
static GLuint gh_pool_tex[GH_POOL_N], gh_pool_buf[GH_POOL_N];
static int gh_pool_tn, gh_pool_bn;
static int gh_pool_activo(void)
{
    if (gh_pool_on < 0) gh_pool_on = !getenv("B3_SIN_POOL_GL");
    return gh_pool_on;
}
void gh_glGenTextures(GLsizei n, GLuint *r)
{
    if (!gh_activo()) { glGenTextures(n, r); return; }
    if (n == 1 && gh_pool_activo()) {
        pthread_mutex_lock(&gh_pool_mx);
        if (gh_pool_tn <= 0) {
            gh_sinc_llamar(S_GENTEX, (uintptr_t)GH_POOL_N, (uintptr_t)gh_pool_tex, 0, 0, 0, 0, 0, 0);
            gh_pool_tn = GH_POOL_N;
        }
        r[0] = gh_pool_tex[--gh_pool_tn];
        pthread_mutex_unlock(&gh_pool_mx);
        return;
    }
    gh_sinc_llamar(S_GENTEX, (uintptr_t)n, (uintptr_t)r, 0, 0, 0, 0, 0, 0);
}
void gh_glGenBuffers(GLsizei n, GLuint *r)
{
    if (!gh_activo()) { glGenBuffers(n, r); return; }
    if (n == 1 && gh_pool_activo()) {
        pthread_mutex_lock(&gh_pool_mx);
        if (gh_pool_bn <= 0) {
            gh_sinc_llamar(S_GENBUF, (uintptr_t)GH_POOL_N, (uintptr_t)gh_pool_buf, 0, 0, 0, 0, 0, 0);
            gh_pool_bn = GH_POOL_N;
        }
        r[0] = gh_pool_buf[--gh_pool_bn];
        pthread_mutex_unlock(&gh_pool_mx);
        return;
    }
    gh_sinc_llamar(S_GENBUF, (uintptr_t)n, (uintptr_t)r, 0, 0, 0, 0, 0, 0);
}
void gh_glGenFramebuffers(GLsizei n, GLuint *r) { if (!gh_activo()) { glGenFramebuffers(n, r); return; } gh_sinc_llamar(S_GENFB, (uintptr_t)n, (uintptr_t)r, 0, 0, 0, 0, 0, 0); }
void gh_glGenRenderbuffers(GLsizei n, GLuint *r) { if (!gh_activo()) { glGenRenderbuffers(n, r); return; } gh_sinc_llamar(S_GENRB, (uintptr_t)n, (uintptr_t)r, 0, 0, 0, 0, 0, 0); }
GLenum gh_glCheckFramebufferStatus(GLenum t) { if (!gh_activo()) return glCheckFramebufferStatus(t); return (GLenum)gh_sinc_llamar(S_FBSTATUS, t, 0, 0, 0, 0, 0, 0, 0); }
void gh_glGetIntegerv(GLenum p, GLint *v)
{
    if (!gh_activo()) { glGetIntegerv(p, v); return; }
    GH_LOCK();      /* what the recorder already knows (the GL thread would give the same after replaying the queue) */
    if (p == GL_FRAMEBUFFER_BINDING) { *v = (GLint)gh_fb; GH_UNLOCK(); return; }
    if (p == GL_ELEMENT_ARRAY_BUFFER_BINDING) { *v = (GLint)gh_ebuf; GH_UNLOCK(); return; }
    if (p == GL_ARRAY_BUFFER_BINDING) { *v = (GLint)gh_abuf; GH_UNLOCK(); return; }
    if (p == GL_CURRENT_PROGRAM) { *v = (GLint)gh_prog; GH_UNLOCK(); return; }
    if (p == GL_VIEWPORT) { v[0] = gh_vp[0]; v[1] = gh_vp[1]; v[2] = gh_vp[2]; v[3] = gh_vp[3]; GH_UNLOCK(); return; }
    GH_UNLOCK();
    gh_sinc_llamar(S_GETINT, p, (uintptr_t)v, 0, 0, 0, 0, 0, 0);
}
void gh_glReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum t, void *d) { if (!gh_activo()) { glReadPixels(x, y, w, h, f, t, d); return; } gh_sinc_llamar(S_READPIX, (uintptr_t)x, (uintptr_t)y, (uintptr_t)w, (uintptr_t)h, f, t, (uintptr_t)d, 0); }
void gh_glFinish(void) { if (!gh_activo()) { glFinish(); return; } gh_sinc_llamar(S_FINISH, 0, 0, 0, 0, 0, 0, 0, 0); }
GLboolean gh_vglInitWithCustomSizes(int a, int b, int c, int d, int e, int f, int g, int h)
{
    if (!gh_activo()) return vglInitWithCustomSizes(a, b, c, d, e, f, g, h);
    {   gh_sinc s; s.tipo = S_INIT; s.a[0] = (uintptr_t)a; s.a[1] = (uintptr_t)b; s.a[2] = (uintptr_t)c; s.a[3] = (uintptr_t)d; s.a[4] = (uintptr_t)e; s.a[5] = (uintptr_t)f; s.a[6] = (uintptr_t)g; s.a[7] = (uintptr_t)h; s.a[8] = 0;
        GH_LOCK(); gh_sinc_enviar(&s); GH_UNLOCK(); return (GLboolean)s.r; }
}
void gh_vglSwapBuffers(GLboolean b)
{
    unsigned long long t0 = 0; unsigned it = 0;
    if (!gh_activo()) { vglSwapBuffers(b); return; }
    GH_LOCK(); { GLboolean *x = (GLboolean *)gh_reservar(OP_SWAP, sizeof(GLboolean)); *x = b; gh_fr_env++; gh_publicar(); } GH_UNLOCK();
    while (gh_fr_env - __atomic_load_n(&gh_fr_hecho, __ATOMIC_ACQUIRE) > 1u) {      /* at most one frame queued ahead of the GL thread */
        if (!t0) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); t0 = (unsigned long long)ts.tv_sec * 1000000ull + ts.tv_nsec / 1000; }
        if (++it < 100) sched_yield(); else usleep(100);
    }
    if (t0) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); gh_esp_us += (unsigned long long)ts.tv_sec * 1000000ull + ts.tv_nsec / 1000 - t0; gh_esp_n++; }
    {   static unsigned long long u0; struct timespec ts; unsigned long long a; clock_gettime(CLOCK_MONOTONIC, &ts); a = (unsigned long long)ts.tv_sec * 1000000ull + ts.tv_nsec / 1000;
        if (!u0) u0 = a; if (a - u0 >= 5000000ull) { boot_log("GLHILO/5s: el hilo de dibujo esperó al de GL %llu ms (%llu esperas); cola %u KB", gh_esp_us / 1000ull, gh_esp_n, (unsigned)((gh_w - __atomic_load_n(&gh_r, __ATOMIC_ACQUIRE)) & (GH_TAM - 1u)) >> 10); gh_esp_us = gh_esp_n = 0; u0 = a; } }
}

/* ---------------------------------------------------------------- backend: GLES (vgl_gles.c) or Vulkan (vkgl.c, B3_VULKAN=1) */
#include "vkgl.h"
static int gh_vk = -1;
#define GB(f) (gh_vk ? vk_##f : f)
/* ---------------------------------------------------------------- (11-dic) GLES state cache on the GL thread
 * GHPERF showed the GL thread ~90 % busy inside the Mali driver, with ~1,300 BindBuffer, ~900 VertexAttribPointer, ~250 BindTexture and
 * ~10 BindFramebuffer (~390 us each) per frame. A call that sets what is already set is dropped here. Forgotten after swap, the screen
 * copy, synchronous calls, links and fixed-function draws (vgl_gles.c binds things itself there). Not used with Vulkan. B3_SIN_CACHE_GL=1: off */
static int gc_on = -1; static unsigned long gc_salt[6]; static unsigned long gc_salt2[6];
unsigned long gh_fusionables, gh_dibs;
static GLuint gc_fb, gc_buf[2], gc_buf_real[2], gc_prog, gc_tex[16]; static int gc_unit;
typedef struct { int ok; GLuint b; GLint size; GLenum type; GLboolean norm; GLsizei stride; const void *p; } gc_ap_t; static gc_ap_t gc_ap[16];
/* (21-dic) Extended state cache on the GL thread: DepthMask, Enable/Disable, DepthFunc, BlendFunc, BlendEquation, CullFace, FrontFace,
 * Enable/DisableVertexAttribArray, and Uniform4fv content dedup (O(1) generation invalidate). Off: B3_SIN_CACHE_GL=1 */
static int gc_dmask = -1, gc_dmask_real = -1; static GLenum gc_dfunc, gc_bsf, gc_bdf, gc_beq, gc_cull, gc_fface;
static uint32_t gc_cap_known, gc_cap_val, gc_cap_rk, gc_cap_rv, gc_va_known, gc_va_val;
#define GC_LAZY_CAPS ((1u << 0) | (1u << 1) | (1u << 2))      /* GL_DEPTH_TEST, GL_BLEND, GL_CULL_FACE */
#define GC_UNI_N 512
#define GC_UNI_MAXV 20
typedef struct { uint32_t gen, prog; GLint loc; GLsizei n; float v[GC_UNI_MAXV * 4]; } gc_uni_t;
static gc_uni_t gc_uni[GC_UNI_N]; static uint32_t gc_uni_gen = 1u;
static int gc_cap_bit(GLenum e)
{
    switch (e) {
    case GL_DEPTH_TEST: return 0;
    case GL_BLEND: return 1;
    case GL_CULL_FACE: return 2;
    case GL_SCISSOR_TEST: return 3;
    case GL_STENCIL_TEST: return 4;
    case GL_POLYGON_OFFSET_FILL: return 5;
    case GL_DITHER: return 6;
    case GL_SAMPLE_ALPHA_TO_COVERAGE: return 7;
    default: return -1;
    }
}
static void gc_olvidar(void)
{
    gc_fb = 0xFFFFFFFFu; gc_buf[0] = gc_buf[1] = gc_buf_real[0] = gc_buf_real[1] = 0xFFFFFFFFu; gc_prog = 0xFFFFFFFFu;
    memset(gc_tex, 0xFF, sizeof gc_tex); gc_unit = -1; memset(gc_ap, 0, sizeof gc_ap);
    gc_dmask = gc_dmask_real = -1; gc_dfunc = gc_bsf = gc_bdf = gc_beq = gc_cull = gc_fface = 0;
    gc_cap_known = gc_cap_val = gc_cap_rk = gc_cap_rv = gc_va_known = gc_va_val = 0;
    if (++gc_uni_gen == 0u) { memset(gc_uni, 0, sizeof gc_uni); gc_uni_gen = 1u; }
}
static int gc_activo(void) { if (gc_on < 0) { gc_on = !gh_vk && !getenv("B3_SIN_CACHE_GL"); gc_olvidar(); boot_log("GLHILO: caché de estado GL %s", gc_on ? "activa" : "desactivada"); } return gc_on; }
static long gh_cpu_ms(void) { static long u_; struct timespec c_; long n_, r_; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &c_); n_ = (long)c_.tv_sec * 1000L + c_.tv_nsec / 1000000L; r_ = n_ - u_; u_ = n_; return r_; }
/* DIAG (11-dic) B3_PASOS=1: one frame every ~5 s: the sequence of framebuffer binds with the draws in each, clears and screen copies (PASOS line) */
static int ps_on = -1, ps_grab; static unsigned ps_nd, ps_fr; static char ps_b[1500]; static int ps_o;
static void ps_ev(char tipo, unsigned v)
{
    if (!ps_grab || ps_o > 1400) return;
    if (ps_nd) { ps_o += snprintf(ps_b + ps_o, sizeof ps_b - ps_o, ":%u", ps_nd); ps_nd = 0; }
    ps_o += snprintf(ps_b + ps_o, sizeof ps_b - ps_o, " %c%X", tipo, v);
}
static void ps_swap(void)
{
    if (ps_on < 0) ps_on = getenv("B3_PASOS") != 0;
    if (!ps_on) return;
    if (ps_grab) { ps_ev('W', 0); boot_log("PASOS fr%u:%s", ps_fr, ps_b); ps_grab = 0; }
    if (!(++ps_fr % 150u)) { ps_grab = 1; ps_o = 0; ps_b[0] = 0; ps_nd = 0; }
}
/* DIAG (11-dic) B3_GPUTIME=1: GPU time of each render pass (timer queries around each framebuffer bind), averaged over 150 frames:
 * GPUPASOS line with "position:framebuffer=ms" per frame and the total */
#define GT_MAXP 24
#define GT_FR 4
static unsigned gh_fb_real;      /* the framebuffer really bound (the state cache forgets it) */
static int gt_on = -1; static unsigned gt_q[GT_FR][GT_MAXP], gt_fb[GT_FR][GT_MAXP]; static int gt_n[GT_FR], gt_cur, gt_abierta, gt_listo[GT_FR];
static double gt_sum[GT_MAXP]; static unsigned gt_sfb[GT_MAXP], gt_nfr;
static void (*gt_gen)(GLsizei, GLuint *); static void (*gt_begin)(GLenum, GLuint); static void (*gt_end)(GLenum); static void (*gt_getu)(GLuint, GLenum, GLuint *); static void (*gt_get64)(GLuint, GLenum, uint64_t *);
static int gt_activo(void)
{
    if (gt_on >= 0) return gt_on;
    gt_on = 0;
    if (gh_vk || !getenv("B3_GPUTIME")) return 0;
    gt_gen = (void (*)(GLsizei, GLuint *))SDL_GL_GetProcAddress("glGenQueriesEXT"); gt_begin = (void (*)(GLenum, GLuint))SDL_GL_GetProcAddress("glBeginQueryEXT");
    gt_end = (void (*)(GLenum))SDL_GL_GetProcAddress("glEndQueryEXT"); gt_getu = (void (*)(GLuint, GLenum, GLuint *))SDL_GL_GetProcAddress("glGetQueryObjectuivEXT");
    gt_get64 = (void (*)(GLuint, GLenum, uint64_t *))SDL_GL_GetProcAddress("glGetQueryObjectui64vEXT");
    if (!gt_gen || !gt_begin || !gt_end || !gt_getu || !gt_get64) { boot_log("GPUPASOS: sin consultas de tiempo"); return 0; }
    { int f; for (f = 0; f < GT_FR; f++) gt_gen(GT_MAXP, gt_q[f]); }
    gt_on = 1; boot_log("GPUPASOS: tiempo de GPU por pasada activo");
    return 1;
}
static void gt_marca(unsigned fb)      /* a pass starts (framebuffer bound): close the previous one, open the next */
{
    if (!gt_activo()) return;
    if (gt_abierta) { gt_end(0x88BF); gt_abierta = 0; }
    if (gt_n[gt_cur] < GT_MAXP) { gt_fb[gt_cur][gt_n[gt_cur]] = fb; gt_begin(0x88BF /* TIME_ELAPSED */, gt_q[gt_cur][gt_n[gt_cur]]); gt_n[gt_cur]++; gt_abierta = 1; }
}
static void gt_fotograma(void)      /* at the swap: close the frame; read the frame GT_FR-1 back */
{
    int f, i;
    if (!gt_activo()) return;
    if (gt_abierta) { gt_end(0x88BF); gt_abierta = 0; }
    gt_listo[gt_cur] = 1;
    f = (gt_cur + 1) % GT_FR;
    if (gt_listo[f]) { GLuint ok = 0; double fr_ = 0;
        gt_getu(gt_q[f][gt_n[f] ? gt_n[f] - 1 : 0], 0x8867 /* RESULT_AVAILABLE */, &ok);
        if (ok) { for (i = 0; i < gt_n[f]; i++) { uint64_t ns = 0; gt_get64(gt_q[f][i], 0x8866 /* RESULT */, &ns); gt_sum[i] += (double)ns / 1e6; gt_sfb[i] = gt_fb[f][i]; fr_ += (double)ns / 1e6; } gt_nfr++; } }
    if (gt_nfr >= 150) { char b[900]; int o = 0; double t = 0; for (i = 0; i < GT_MAXP && gt_sum[i] > 0; i++) { o += snprintf(b + o, sizeof b - o, " %d:%X=%.2f", i, gt_sfb[i], gt_sum[i] / gt_nfr); t += gt_sum[i] / gt_nfr; }
        boot_log("GPUPASOS/150 fotogramas, ms de GPU por pasada:%s | total %.1f ms", b, t); memset(gt_sum, 0, sizeof gt_sum); gt_nfr = 0; }
    gt_cur = f; gt_n[gt_cur] = 0; gt_listo[gt_cur] = 0;
    gt_marca(0xFFFFu);      /* the frame's first pass (whatever is bound) */
}
static void c_glBindFramebuffer(GLenum t, GLuint id)
{
    if (gc_activo() && t == GL_FRAMEBUFFER && gc_fb == id) { gc_salt[0]++; return; }
    ps_ev('B', id);
    if (t == GL_FRAMEBUFFER) { gt_marca(id); gh_fb_real = id; }
    if (ps_grab) { struct timespec a_, b_, c_, d_; clock_gettime(CLOCK_MONOTONIC, &a_); clock_gettime(CLOCK_THREAD_CPUTIME_ID, &c_); GB(glBindFramebuffer)(t, id); clock_gettime(CLOCK_MONOTONIC, &b_); clock_gettime(CLOCK_THREAD_CPUTIME_ID, &d_);
        if (ps_o < 1400) ps_o += snprintf(ps_b + ps_o, sizeof ps_b - ps_o, "@%ld/%ld", (long)((b_.tv_sec - a_.tv_sec) * 1000000L + (b_.tv_nsec - a_.tv_nsec) / 1000L), (long)((d_.tv_sec - c_.tv_sec) * 1000000L + (d_.tv_nsec - c_.tv_nsec) / 1000L)); }
    else
    GB(glBindFramebuffer)(t, id); gc_fb = t == GL_FRAMEBUFFER ? id : 0xFFFFFFFFu;
}
static void c_buf_sinc(int k)
{
    GLenum t = k ? GL_ELEMENT_ARRAY_BUFFER : GL_ARRAY_BUFFER;
    if (gc_buf[k] != 0xFFFFFFFFu && gc_buf_real[k] != gc_buf[k]) {
        GB(glBindBuffer)(t, gc_buf[k]);
        gc_buf_real[k] = gc_buf[k];
    }
}
static void c_glBindBuffer(GLenum t, GLuint id)
{
    int k = t == GL_ARRAY_BUFFER ? 0 : t == GL_ELEMENT_ARRAY_BUFFER ? 1 : -1;
    if (gc_activo() && k >= 0) {
        if (gc_buf[k] == id) { gc_salt[1]++; return; }
        gc_buf[k] = id;
        if (id == 0u) { gc_salt[1]++; return; }      /* (21-dic) lazy unbind: applied only when a draw/attrib/upload actually needs buffer 0 */
        GB(glBindBuffer)(t, id); gc_buf_real[k] = id; return;
    }
    GB(glBindBuffer)(t, id); if (k >= 0) gc_buf[k] = gc_buf_real[k] = id;
}
static void c_glActiveTexture(GLenum u)
{
    int n = (int)(u - GL_TEXTURE0);
    if (gc_activo() && n == gc_unit) return;
    GB(glActiveTexture)(u); gc_unit = (n >= 0 && n < 16) ? n : -1;
}
static void c_glBindTexture(GLenum t, GLuint id)
{
    if (gc_activo() && t == GL_TEXTURE_2D && gc_unit >= 0 && gc_tex[gc_unit] == id) { gc_salt[2]++; return; }
    GB(glBindTexture)(t, id); if (gc_unit >= 0) gc_tex[gc_unit] = t == GL_TEXTURE_2D ? id : 0xFFFFFFFFu;
}
static void c_glUseProgram(GLuint pr)
{
    if (gc_activo() && gc_prog == pr) { gc_salt[3]++; return; }
    GB(glUseProgram)(pr); gc_prog = pr;
}
static void c_estado_sinc(void)
{
    static const GLenum lazy_e[3] = { GL_DEPTH_TEST, GL_BLEND, GL_CULL_FACE };
    uint32_t diff; int i;
    if (!gc_activo()) return;
    diff = (gc_cap_known & GC_LAZY_CAPS) & ((~gc_cap_rk) | (gc_cap_val ^ gc_cap_rv));
    if (diff) {
        for (i = 0; i < 3; i++) {
            uint32_t m = 1u << i;
            if (diff & m) {
                if (gc_cap_val & m) GB(glEnable)(lazy_e[i]); else GB(glDisable)(lazy_e[i]);
                gc_cap_rk |= m;
                if (gc_cap_val & m) gc_cap_rv |= m; else gc_cap_rv &= ~m;
            }
        }
    }
    if (gc_dmask >= 0 && gc_dmask_real != gc_dmask) { GB(glDepthMask)(gc_dmask ? GL_TRUE : GL_FALSE); gc_dmask_real = gc_dmask; }
}
static void c_glEnable(GLenum e)
{
    int b = gc_cap_bit(e);
    if (gc_activo() && b >= 0) {
        uint32_t m = 1u << b;
        if ((gc_cap_known & m) && (gc_cap_val & m)) { gc_salt2[0]++; return; }
        gc_cap_known |= m; gc_cap_val |= m;
        if (m & GC_LAZY_CAPS) { gc_salt2[0]++; return; }
    }
    GB(glEnable)(e);
}
static void c_glDisable(GLenum e)
{
    int b = gc_cap_bit(e);
    if (gc_activo() && b >= 0) {
        uint32_t m = 1u << b;
        if ((gc_cap_known & m) && !(gc_cap_val & m)) { gc_salt2[0]++; return; }
        gc_cap_known |= m; gc_cap_val &= ~m;
        if (m & GC_LAZY_CAPS) { gc_salt2[0]++; return; }
    }
    GB(glDisable)(e);
}
static void c_glDepthMask(GLboolean m)
{
    int v = m ? 1 : 0;
    if (gc_activo()) {
        if (gc_dmask == v) { gc_salt2[1]++; return; }
        gc_dmask = v; gc_salt2[1]++; return;
    }
    GB(glDepthMask)(m); gc_dmask = gc_dmask_real = v;
}
static void c_glDepthFunc(GLenum f)
{
    if (gc_activo() && gc_dfunc == f) { gc_salt2[2]++; return; }
    GB(glDepthFunc)(f); gc_dfunc = f;
}
static void c_glBlendFunc(GLenum s, GLenum d)
{
    if (gc_activo() && gc_bsf == s && gc_bdf == d) { gc_salt2[3]++; return; }
    GB(glBlendFunc)(s, d); gc_bsf = s; gc_bdf = d;
}
static void c_glBlendEquation(GLenum m)
{
    if (gc_activo() && gc_beq == m) { gc_salt2[3]++; return; }
    GB(glBlendEquation)(m); gc_beq = m;
}
static void c_glCullFace(GLenum m)
{
    if (gc_activo() && gc_cull == m) { gc_salt2[3]++; return; }
    GB(glCullFace)(m); gc_cull = m;
}
static void c_glFrontFace(GLenum m)
{
    if (gc_activo() && gc_fface == m) { gc_salt2[3]++; return; }
    GB(glFrontFace)(m); gc_fface = m;
}
static void c_glEnableVertexAttribArray(GLuint i)
{
    if (gc_activo() && i < 16u) { uint32_t m = 1u << i; if ((gc_va_known & m) && (gc_va_val & m)) { gc_salt2[4]++; return; } gc_va_known |= m; gc_va_val |= m; }
    GB(glEnableVertexAttribArray)(i);
}
static void c_glDisableVertexAttribArray(GLuint i)
{
    if (gc_activo() && i < 16u) { uint32_t m = 1u << i; if ((gc_va_known & m) && !(gc_va_val & m)) { gc_salt2[4]++; return; } gc_va_known |= m; gc_va_val &= ~m; }
    GB(glDisableVertexAttribArray)(i);
}
static void c_glUniform4fv(GLint loc, GLsizei n, const GLfloat *v)
{
    if (gc_activo() && loc >= 0 && n > 0 && n <= GC_UNI_MAXV && gc_prog != 0xFFFFFFFFu) {
        uint32_t h = ((gc_prog * 2654435761u) ^ ((uint32_t)loc * 40503u)) & (GC_UNI_N - 1u);
        gc_uni_t *e = &gc_uni[h]; size_t nb = (size_t)n * 16u;
        if (e->gen == gc_uni_gen && e->prog == gc_prog && e->loc == loc && e->n == n && !memcmp(e->v, v, nb)) { gc_salt2[5]++; return; }
        GB(glUniform4fv)(loc, n, v);
        e->gen = gc_uni_gen; e->prog = gc_prog; e->loc = loc; e->n = n; memcpy(e->v, v, nb);
        return;
    }
    GB(glUniform4fv)(loc, n, v);
}
static void c_glVertexAttribPointer(GLuint i, GLint size, GLenum type, GLboolean norm, GLsizei stride, const void *ptr)
{
    if (gc_activo() && i < 16 && gc_buf[0] != 0xFFFFFFFFu) {
        gc_ap_t *e = &gc_ap[i];
        if (e->ok && e->b == gc_buf[0] && e->size == size && e->type == type && e->norm == norm && e->stride == stride && e->p == ptr) { gc_salt[4]++; return; }
        c_buf_sinc(0);
        GB(glVertexAttribPointer)(i, size, type, norm, stride, ptr);
        e->ok = 1; e->b = gc_buf[0]; e->size = size; e->type = type; e->norm = norm; e->stride = stride; e->p = ptr; return; }
    if (gc_activo()) c_buf_sinc(0);
    GB(glVertexAttribPointer)(i, size, type, norm, stride, ptr); if (i < 16) gc_ap[i].ok = 0;
}
static void c_glDeleteBuffers(GLsizei n, const GLuint *ids)
{
    int i, k; GB(glDeleteBuffers)(n, ids);
    for (i = 0; i < n; i++) { for (k = 0; k < 2; k++) { if (gc_buf[k] == ids[i]) gc_buf[k] = 0; if (gc_buf_real[k] == ids[i]) gc_buf_real[k] = 0; } for (k = 0; k < 16; k++) if (gc_ap[k].ok && gc_ap[k].b == ids[i]) gc_ap[k].ok = 0; }
}
static void c_glDeleteTextures(GLsizei n, const GLuint *ids)
{
    int i, k; GB(glDeleteTextures)(n, ids);
    for (i = 0; i < n; i++) for (k = 0; k < 16; k++) if (gc_tex[k] == ids[i]) gc_tex[k] = 0;
}
/* ---------------------------------------------------------------- GL thread */
extern void vgl_hilo_gl_es_este(void);      /* vgl_gles.c: this thread owns the context from now on */
static void gh_ejecutar_val(const gh_val *v)
{
    const uint32_t *a = v->a; const float *x = v->x;
    switch (v->f) {
    case F_DISABLE: c_glDisable(a[0]); break; case F_ENABLE: c_glEnable(a[0]); break;
    case F_BINDBUF: c_glBindBuffer(a[0], a[1]); break; case F_TEXPARI: GB(glTexParameteri)(a[0], a[1], (GLint)a[2]); break;
    case F_BINDTEX: c_glBindTexture(a[0], a[1]); break; case F_BINDFB: c_glBindFramebuffer(a[0], a[1]); break;
    case F_MATMODE: GB(glMatrixMode)(a[0]); break; case F_ENCS: GB(glEnableClientState)(a[0]); break; case F_DISCS: GB(glDisableClientState)(a[0]); break;
    case F_DEPTHMASK: c_glDepthMask((GLboolean)a[0]); break; case F_VIEWPORT: GB(glViewport)((GLint)a[0], (GLint)a[1], (GLsizei)a[2], (GLsizei)a[3]); break;
    case F_CLEARCOLOR: GB(glClearColor)(x[0], x[1], x[2], x[3]); break; case F_ACTTEX: c_glActiveTexture(a[0]); break;
    case F_USEPROG: c_glUseProgram(a[0]); break; case F_LOADID: GB(glLoadIdentity)(); break; case F_UNI1F: GB(glUniform1f)((GLint)a[0], x[0]); break;
    case F_DISVA: c_glDisableVertexAttribArray(a[0]); break; case F_ENVA: c_glEnableVertexAttribArray(a[0]); break;
    case F_UNI1I: GB(glUniform1i)((GLint)a[0], (GLint)a[1]); break; case F_SCISSOR: GB(glScissor)((GLint)a[0], (GLint)a[1], (GLsizei)a[2], (GLsizei)a[3]); break;
    case F_PUSHM: GB(glPushMatrix)(); break; case F_POPM: GB(glPopMatrix)(); break; case F_BLENDFUNC: c_glBlendFunc(a[0], a[1]); break;
    case F_ORTHO: GB(glOrthof)(x[0], x[1], x[2], x[3], x[4], x[5]); break; case F_FRONTFACE: c_glFrontFace(a[0]); break;
    case F_FBTEX: GB(glFramebufferTexture2D)(a[0], a[1], a[2], a[3], (GLint)a[4]); break; case F_FBRB: GB(glFramebufferRenderbuffer)(a[0], a[1], a[2], a[3]); break;
    case F_DEPTHFUNC: c_glDepthFunc(a[0]); break; case F_CULLFACE: c_glCullFace(a[0]); break; case F_BLENDEQ: c_glBlendEquation(a[0]); break;
    case F_BINDRB: GB(glBindRenderbuffer)(a[0], a[1]); break; case F_RBSTORAGE: GB(glRenderbufferStorage)(a[0], a[1], (GLsizei)a[2], (GLsizei)a[3]); break;
    case F_PIXSTORE: GB(glPixelStorei)(a[0], (GLint)a[1]); break; case F_ATTACH: GB(glAttachShader)(a[0], a[1]); break; case F_LINK: c_estado_sinc(); GB(glLinkProgram)(a[0]); gc_olvidar(); break;
    case F_COMPILE: GB(glCompileShader)(a[0]); break; case F_DELSH: GB(glDeleteShader)(a[0]); break; case F_CLEAR: c_estado_sinc(); ps_ev('C', a[0]); if (ps_grab) { struct timespec a_, b_; clock_gettime(CLOCK_MONOTONIC, &a_); GB(glClear)(a[0]); clock_gettime(CLOCK_MONOTONIC, &b_); if (ps_o < 1400) ps_o += snprintf(ps_b + ps_o, sizeof ps_b - ps_o, "@%ld", (long)((b_.tv_sec - a_.tv_sec) * 1000000L + (b_.tv_nsec - a_.tv_nsec) / 1000L)); } else GB(glClear)(a[0]); break;
    case F_ATR4F: GB(glVertexAttrib4f)(a[0], x[0], x[1], x[2], x[3]); break; case F_VBLANK: GB(vglWaitVblankStart)((GLboolean)a[0]); break;
    case F_TRIPLE: GB(vglUseTripleBuffering)((GLboolean)a[0]); break; case F_GC: GB(vglSetupGarbageCollector)((int)a[0], (int)a[1]); break;
    case F_AREA: if (!gh_vk) { extern void vgl_area_pantalla(int, int); vgl_area_pantalla((int)a[0], (int)a[1]); } break;
    case F_COPYSCR: c_estado_sinc(); ps_ev('S', a[0]); { extern void vgl_copiar_pantalla(GLuint, int, int, int, int, int, int); extern void vk_vgl_copiar_pantalla(GLuint, int, int, int, int, int, int);
        GB(vgl_copiar_pantalla)(a[0], (int)(a[1] & 0xFFFFu), (int)(a[1] >> 16), (int)(a[2] & 0xFFFFu), (int)(a[2] >> 16), (int)(a[3] & 0xFFFFu), (int)(a[3] >> 16)); gc_olvidar(); } break;
    case F_INVFB: if (!gh_vk) { extern void vgl_invalidar_fb(int); vgl_invalidar_fb((int)a[0]); } break;
    case F_BLITRT: c_estado_sinc(); if (!gh_vk) { extern void vgl_blit_rt(GLuint, int, int, int, int, int, int);
        vgl_blit_rt(a[0], (int)(a[1] & 0xFFFFu), (int)(a[1] >> 16), (int)(a[2] & 0xFFFFu), (int)(a[2] >> 16), (int)(a[3] & 0xFFFFu), (int)(a[3] >> 16)); gc_olvidar(); } break;
    }
}

/* ---------------------------------------------------------------- (11-dic) vertex stream (GLES path)
 * Draws whose vertices or indices are in client memory (HUD, sprites, skid marks, fixed-function batches...) cost the Mali driver ~75 us
 * each against ~30 us from buffers: it scans the indices for the vertex range and allocates and copies on every call. Their data is
 * copied here into one GL buffer, mapped once (GL_EXT_buffer_storage; else glBufferSubData), in three per-frame segments guarded by fences,
 * and drawn with a base vertex. Fixed-function draws keep the old path (vgl_gles.c emulates them with client arrays). B3_STREAM=1: on (off by default) */
#define ST_TAM (12u << 20)
#define ST_SEG (ST_TAM / 3u)
typedef void *(*st_sync_t)(GLenum, GLbitfield); typedef GLenum (*st_wait_t)(void *, GLbitfield, uint64_t); typedef void (*st_del_t)(void *);
static int st_on = -1; static GLuint st_b; static uint8_t *st_p; static uint32_t st_pos, st_seg; static void *st_valla[3];
static st_sync_t st_fence; static st_wait_t st_cwait; static st_del_t st_delsync; static unsigned long st_n, st_no;
extern int vgl_glDrawElementsBaseVertex(GLenum, GLsizei, GLenum, const GLvoid *, GLint);
static int st_activo(void)
{
    if (st_on >= 0) return st_on;
    st_on = 0;
    if (gh_vk || !getenv("B3_STREAM")) return 0;      /* opt-in: measured no gain (the driver costs the same per draw from client memory or from the stream) */
    st_fence = (st_sync_t)SDL_GL_GetProcAddress("glFenceSync"); st_cwait = (st_wait_t)SDL_GL_GetProcAddress("glClientWaitSync"); st_delsync = (st_del_t)SDL_GL_GetProcAddress("glDeleteSync");
    if (!st_fence || !st_cwait || !st_delsync) { boot_log("GLHILO: flujo de vértices sin fences: desactivado"); return 0; }
    glGenBuffers(1, &st_b); glBindBuffer(GL_ARRAY_BUFFER, st_b);
    {   void (*bs)(GLenum, GLsizeiptr, const void *, GLbitfield) = (void (*)(GLenum, GLsizeiptr, const void *, GLbitfield))SDL_GL_GetProcAddress("glBufferStorageEXT");
        void *(*mr)(GLenum, GLintptr, GLsizeiptr, GLbitfield) = (void *(*)(GLenum, GLintptr, GLsizeiptr, GLbitfield))SDL_GL_GetProcAddress("glMapBufferRange");
        const char *ex = (const char *)glGetString(GL_EXTENSIONS);
        if (bs && mr && ex && strstr(ex, "GL_EXT_buffer_storage")) {
            bs(GL_ARRAY_BUFFER, ST_TAM, NULL, 0x0002 | 0x0040 | 0x0080);      /* MAP_WRITE | MAP_PERSISTENT_EXT | MAP_COHERENT_EXT */
            st_p = (uint8_t *)mr(GL_ARRAY_BUFFER, 0, ST_TAM, 0x0002 | 0x0040 | 0x0080);
        }
        if (!st_p) glBufferData(GL_ARRAY_BUFFER, ST_TAM, NULL, GL_STREAM_DRAW); }
    glBindBuffer(GL_ARRAY_BUFFER, 0); gc_buf[0] = gc_buf_real[0] = 0;
    st_on = 1; st_seg = 0; st_pos = 0;
    boot_log("GLHILO: flujo de vértices de %u MB (%s)", ST_TAM >> 20, st_p ? "mapeado (buffer_storage)" : "glBufferSubData");
    return 1;
}
static void st_fotograma(void)      /* at each swap: fence the segment just used, move to the next once the GPU is done with it */
{
    if (st_on <= 0) return;
    if (st_valla[st_seg]) st_delsync(st_valla[st_seg]);
    st_valla[st_seg] = st_fence(0x9117 /* GPU_COMMANDS_COMPLETE */, 0);
    st_seg = (st_seg + 1u) % 3u; st_pos = 0;
    if (st_valla[st_seg]) { st_cwait(st_valla[st_seg], 0x00000001 /* FLUSH */, 100000000ull); st_delsync(st_valla[st_seg]); st_valla[st_seg] = NULL; }
}
static uint32_t st_poner(const void *src, uint32_t n)      /* offset in the buffer, or 0xFFFFFFFF if the frame's segment is full */
{
    uint32_t o = (st_pos + 15u) & ~15u;
    if (o + n > ST_SEG) return 0xFFFFFFFFu;
    o += st_seg * ST_SEG; st_pos = o - st_seg * ST_SEG + n;
    if (st_p) memcpy(st_p + o, src, n);
    else { c_glBindBuffer(GL_ARRAY_BUFFER, st_b); glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)o, (GLsizeiptr)n, src); }
    return o;
}
/* the draw from the stream; 0 = not possible (the caller draws from client memory as before) */
static int st_dibujar(const gh_dib *c)
{
    const uint8_t *p = (const uint8_t *)(c + 1); uint32_t off[19], io = 0xFFFFFFFFu, isz; int i;
    if (!st_activo() || gc_prog == 0 || gc_prog == 0xFFFFFFFFu) return 0;
    for (i = 0; i < c->ndat; i++) if (c->d[i].ff) return 0;
    if (c->elementos && c->idx_desp == 0xFFFFFFFFu) return 0;      /* indices in a buffer with client vertices: not here */
    isz = c->tipo_idx == GL_UNSIGNED_INT ? 4u : c->tipo_idx == GL_UNSIGNED_SHORT ? 2u : 1u;
    for (i = 0; i < c->ndat; i++) {      /* each attribute's copied range starts at vertex vmin: [desp, desp + span) */
        const gh_dat *d = &c->d[i]; uint32_t el = (uint32_t)d->size * gh_tam_tipo(d->type), st = d->stride ? (uint32_t)d->stride : el;
        uint32_t ult = c->elementos ? 0u : 0u, span; (void)ult;
        span = (uint32_t)(c->elementos ? 0u : 0u);
        {   /* span = bytes copied by the recorder: from vmin to vmax; recomputed from the next attribute's offset or the command end */
            uint32_t fin = (i + 1 < c->ndat) ? c->d[i + 1].desp : 0u;
            if (!fin) { const gh_cab *cab = (const gh_cab *)((const uint8_t *)c - sizeof(gh_cab)); fin = cab->len - (uint32_t)sizeof(gh_cab) - (uint32_t)sizeof(gh_dib); }
            span = fin - d->desp; }
        (void)st;
        if ((off[i] = st_poner(p + d->desp, span)) == 0xFFFFFFFFu) { st_no++; return 0; } }
    if (c->elementos) { if ((io = st_poner(p + c->idx_desp, c->ibytes)) == 0xFFFFFFFFu) { st_no++; return 0; } }
    c_glBindBuffer(GL_ARRAY_BUFFER, st_b);
    for (i = 0; i < c->ndat; i++) { const gh_dat *d = &c->d[i]; c_glVertexAttribPointer(d->k, d->size, d->type, d->norm, d->stride, (const void *)(uintptr_t)off[i]); }
    if (c->elementos) {
        GLuint eb = gc_buf[1]; c_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, st_b);
        if (!vgl_glDrawElementsBaseVertex(c->modo, c->n, c->tipo_idx, (const void *)(uintptr_t)io, -(GLint)c->vmin)) { c_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, eb); return -1; }
        c_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, eb == 0xFFFFFFFFu ? 0u : eb);
    } else GB(glDrawArrays)(c->modo, c->first - (GLint)c->vmin, c->n);
    c_glBindBuffer(GL_ARRAY_BUFFER, c->abuf);
    st_n++; (void)isz;
    return 1;
}
static void gh_ejecutar_dib(const gh_dib *c)
{
    const uint8_t *p = (const uint8_t *)(c + 1); int i, tocado = 0;
    if (c->ndat > 0 || (c->elementos && c->idx_desp != 0xFFFFFFFFu)) { int r_ = st_dibujar(c); if (r_ == 1) return; }
    for (i = 0; i < c->ndat; i++) {
        const gh_dat *d = &c->d[i]; const void *ptr = p + d->desp - d->base;
        if (!d->ff) { if (!tocado && c->abuf) { c_glBindBuffer(GL_ARRAY_BUFFER, 0); tocado = 1; } c_glVertexAttribPointer(d->k, d->size, d->type, d->norm, d->stride, ptr); }
        else if (d->k == 0) GB(glVertexPointer)(d->size, d->type, d->stride, ptr); else if (d->k == 1) GB(glColorPointer)(d->size, d->type, d->stride, ptr); else GB(glTexCoordPointer)(d->size, d->type, d->stride, ptr);
    }
    if (tocado) c_glBindBuffer(GL_ARRAY_BUFFER, c->abuf);
    if (gc_prog == 0) { gc_buf[0] = gc_buf[1] = gc_buf_real[0] = gc_buf_real[1] = 0xFFFFFFFFu; memset(gc_ap, 0, sizeof gc_ap); }      /* fixed function (vgl ff_antes/ff_despues) */
    if (c->elementos) {
        if (gc_activo()) c_buf_sinc(1);
        static int rg_ = -1; extern int vgl_glDrawRangeElements(GLenum, GLuint, GLuint, GLsizei, GLenum, const void *);
        if (rg_ < 0) { rg_ = !gh_vk && !getenv("B3_SIN_RANGO"); boot_log("GLHILO: glDrawRangeElements para índices del cliente %s", rg_ ? "sí" : "no"); }
        if (rg_ && c->rango && c->idx_desp != 0xFFFFFFFFu && vgl_glDrawRangeElements(c->modo, c->vmin, c->vmax, c->n, c->tipo_idx, p + c->idx_desp)) return;      /* (11-dic) the range is known: the driver need not scan the indices */
        GB(glDrawElements)(c->modo, c->n, c->tipo_idx, c->idx_desp != 0xFFFFFFFFu ? (const void *)(p + c->idx_desp) : (const void *)c->idx_off); }
    else GB(glDrawArrays)(c->modo, c->first, c->n);
}
static void gh_ejecutar_sinc(gh_sinc *s)
{
    uintptr_t *a = s->a;
    switch (s->tipo) {
    case S_DIBE: GB(glDrawElements)((GLenum)a[0], (GLsizei)a[1], (GLenum)a[2], (const void *)a[3]); break;
    case S_UNILOC: s->r = GB(glGetUniformLocation)((GLuint)a[0], (const GLchar *)a[1]); break;
    case S_PROGIV: GB(glGetProgramiv)((GLuint)a[0], (GLenum)a[1], (GLint *)a[2]); break;
    case S_SHIV: GB(glGetShaderiv)((GLuint)a[0], (GLenum)a[1], (GLint *)a[2]); break;
    case S_SHLOG: GB(glGetShaderInfoLog)((GLuint)a[0], (GLsizei)a[1], (GLsizei *)a[2], (GLchar *)a[3]); break;
    case S_PROGLOG: GB(glGetProgramInfoLog)((GLuint)a[0], (GLsizei)a[1], (GLsizei *)a[2], (GLchar *)a[3]); break;
    case S_CREAPROG: s->r = (intptr_t)GB(glCreateProgram)(); break;
    case S_CREASH: s->r = (intptr_t)GB(glCreateShader)((GLenum)a[0]); break;
    case S_GENTEX: GB(glGenTextures)((GLsizei)a[0], (GLuint *)a[1]); break;
    case S_GENBUF: GB(glGenBuffers)((GLsizei)a[0], (GLuint *)a[1]); break;
    case S_GENFB: GB(glGenFramebuffers)((GLsizei)a[0], (GLuint *)a[1]); break;
    case S_GENRB: GB(glGenRenderbuffers)((GLsizei)a[0], (GLuint *)a[1]); break;
    case S_FBSTATUS: s->r = (intptr_t)GB(glCheckFramebufferStatus)((GLenum)a[0]); break;
    case S_GETINT: GB(glGetIntegerv)((GLenum)a[0], (GLint *)a[1]); break;
    case S_READPIX: GB(glReadPixels)((GLint)a[0], (GLint)a[1], (GLsizei)a[2], (GLsizei)a[3], (GLenum)a[4], (GLenum)a[5], (void *)a[6]); break;
    case S_FINISH: GB(glFinish)(); break;
    case S_INIT: s->r = GB(vglInitWithCustomSizes)((int)a[0], (int)a[1], (int)a[2], (int)a[3], (int)a[4], (int)a[5], (int)a[6], (int)a[7]); break;
    case S_PROGFIN: {
        GLuint prog = (GLuint)a[0];
        const char *const *names = (const char *const *)a[1];
        GLint *locs = (GLint *)a[2];
        int nlocs = (int)a[3], bind_tx = (int)a[4], i;
        GLint ok = 0;
        GB(glGetProgramiv)(prog, GL_LINK_STATUS, &ok);
        s->r = ok;
        if (ok) {
            for (i = 0; i < nlocs; i++) locs[i] = GB(glGetUniformLocation)(prog, names[i]);
            if (bind_tx) {
                GLint prev = 0;
                char nm[4] = "tx0";
                GB(glGetIntegerv)(GL_CURRENT_PROGRAM, &prev);
                GB(glUseProgram)(prog);
                for (i = 0; i < 4; i++) {
                    GLint l; nm[2] = (char)('0' + i);
                    l = GB(glGetUniformLocation)(prog, nm);
                    if (l >= 0) GB(glUniform1i)(l, i);
                }
                GB(glUseProgram)((GLuint)prev);
            }
        }
        break;
    }
    }
    __atomic_store_n(&s->hecho, 1, __ATOMIC_RELEASE);
}
static void *gh_hilo(void *arg)
{
    (void)arg;
    vgl_hilo_gl_es_este();
    gh_vk = vk_activo();
    if (gh_vk) boot_log("GLHILO: motor Vulkan (B3_VULKAN=1)");
    boot_log("GLHILO: hilo de GL en marcha (cola de %u MB)", GH_TAM >> 20);
    for (;;) {
        uint32_t r = gh_r, w = __atomic_load_n(&gh_w, __ATOMIC_ACQUIRE);
        if (r == w) {
            unsigned k;
            for (k = 0; k < 200 && __atomic_load_n(&gh_w, __ATOMIC_ACQUIRE) == r; k++) sched_yield();
            if (__atomic_load_n(&gh_w, __ATOMIC_ACQUIRE) != r) continue;
            pthread_mutex_lock(&gh_mx);
            __atomic_store_n(&gh_dormido, 1, __ATOMIC_SEQ_CST);
            while (__atomic_load_n(&gh_w, __ATOMIC_SEQ_CST) == r) { struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); ts.tv_nsec += 2000000; if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; } pthread_cond_timedwait(&gh_cv, &gh_mx, &ts); }
            __atomic_store_n(&gh_dormido, 0, __ATOMIC_SEQ_CST);
            pthread_mutex_unlock(&gh_mx);
            continue;
        }
        {   gh_cab *c = (gh_cab *)(gh_buf + r); const void *d = c + 1;
            /* (11-dic) B3_GHPERF=1: time of each command type on this thread (= driver time per GL call kind), GHPERF/5s */
            static int gp_ = -1; static unsigned long long gpt_[64], gpu0_; static unsigned gpn_[64]; unsigned long long q0_ = 0; int kind_ = -1;
            if (gp_ < 0) gp_ = getenv("B3_GHPERF") != 0;
            if (c->op == OP_WRAP) { __atomic_store_n(&gh_r, 0u, __ATOMIC_RELEASE); continue; }
            if (gp_) { struct timespec ts_; clock_gettime(CLOCK_MONOTONIC, &ts_); q0_ = (unsigned long long)ts_.tv_sec * 1000000000ull + (unsigned long long)ts_.tv_nsec;
                kind_ = c->op == OP_V1 ? (int)((const gh_val *)d)->f : 48 + (int)c->op % 16;
                if (c->op == OP_DIBUJO) { const gh_dib *g_ = (const gh_dib *)d; kind_ = (g_->ndat > 0 || (g_->elementos && g_->idx_desp != 0xFFFFFFFFu)) ? 44 : 45; } }      /* 44 = draw with client memory (copied by the driver), 45 = draw from buffers only */
            switch (c->op) {
            case OP_V1: gh_ejecutar_val((const gh_val *)d); break;
            case OP_UNI4: { const gh_uni *u = (const gh_uni *)d; c_glUniform4fv(u->loc, u->n, u->v); } break;
            case OP_ATR4FV: { const gh_a4 *x = (const gh_a4 *)d; GB(glVertexAttrib4fv)(x->i, x->v); } break;
            case OP_DELBUF: { const gh_ids *x = (const gh_ids *)d; c_glDeleteBuffers(x->n, x->id); } break;
            case OP_DELTEX: { const gh_ids *x = (const gh_ids *)d; c_glDeleteTextures(x->n, x->id); } break;
            case OP_BUFDATA: { const gh_bd *x = (const gh_bd *)d; if (gc_activo()) c_buf_sinc(x->t == GL_ELEMENT_ARRAY_BUFFER ? 1 : 0); GB(glBufferData)(x->t, x->n, x->hay ? x->d : NULL, x->uso); } break;
            case OP_TEXIMG: { const gh_ti *x = (const gh_ti *)d; GB(glTexImage2D)(x->t, x->lv, x->ifmt, x->w, x->h, x->borde, x->fmt, x->tipo, x->hay ? x->d : NULL); } break;
            case OP_SHSRC: { const gh_ss *x = (const gh_ss *)d; const GLchar *s_ = x->txt; GB(glShaderSource)(x->s, 1, &s_, NULL); } break;
            case OP_ATRPTR: { const gh_ap *x = (const gh_ap *)d; c_glVertexAttribPointer(x->i, x->size, x->type, x->norm, x->stride, (const void *)x->off); } break;
            case OP_DIBUJO: ps_nd++;
                {   /* DIAG (11-dic) B3_SALTA_FB="6,7": draws into those framebuffers are skipped (what each pass costs the GPU) */
                    static int sf_ = -1; static unsigned sfm_; if (sf_ < 0) { const char *e_ = getenv("B3_SALTA_FB"); sf_ = e_ != 0; sfm_ = 0; while (e_ && *e_) { unsigned v_ = (unsigned)strtoul(e_, (char **)&e_, 10); if (v_ < 32) sfm_ |= 1u << v_; if (*e_) e_++; } }
                    if (sf_ && gh_fb_real < 32u && (sfm_ >> gh_fb_real & 1u)) break; }
                c_estado_sinc();
                gh_ejecutar_dib((const gh_dib *)d); break;
            case OP_SYNC: if (gc_activo()) { c_buf_sinc(0); c_buf_sinc(1); c_estado_sinc(); } gh_ejecutar_sinc(*(gh_sinc *const *)d); gc_olvidar(); break;
            case OP_BINDATTR: { const gh_ba *x = (const gh_ba *)d; GB(glBindAttribLocation)(x->p, x->i, x->nom); } break;
            case OP_SWAP: c_estado_sinc(); gt_fotograma(); ps_swap(); st_fotograma(); GB(vglSwapBuffers)(*(const GLboolean *)d); gc_olvidar(); __atomic_store_n(&gh_fr_hecho, gh_fr_hecho + 1u, __ATOMIC_RELEASE); break;
            default: { static int av; if (av++ < 5) boot_log("GLHILO: orden desconocida %u en %u", c->op, r); } break;
            }
            {   /* (11-dic) DIAG mergeable draws: a draw with nothing executed since the previous draw except attribute pointers / array-buffer binds */
                static int cambio_ = 1; extern unsigned long gh_fusionables, gh_dibs;
                if (gp_) { if (c->op == OP_DIBUJO) { gh_dibs++; if (!cambio_) gh_fusionables++; cambio_ = 0; }
                    else if (!(c->op == OP_ATRPTR || (c->op == OP_V1 && (((const gh_val *)d)->f == F_BINDBUF || ((const gh_val *)d)->f == F_ENVA || ((const gh_val *)d)->f == F_DISVA)))) cambio_ = 1; } }
            if (gp_ && kind_ >= 0 && kind_ < 64) { struct timespec ts_; unsigned long long a_; clock_gettime(CLOCK_MONOTONIC, &ts_); a_ = (unsigned long long)ts_.tv_sec * 1000000000ull + (unsigned long long)ts_.tv_nsec;
                gpt_[kind_] += a_ - q0_; gpn_[kind_]++;
                if (!gpu0_) gpu0_ = a_;
                if (a_ - gpu0_ > 5000000000ull) { static const char *nf_[] = { "Disable", "Enable", "BindBuffer", "TexParameteri", "BindTexture", "BindFramebuffer", "MatrixMode", "EnableCS", "DisableCS", "DepthMask",
                        "Viewport", "ClearColor", "ActiveTexture", "UseProgram", "LoadIdentity", "Uniform1f", "DisableVA", "EnableVA", "Uniform1i", "Scissor", "PushMatrix", "PopMatrix", "BlendFunc",
                        "Ortho", "FrontFace", "FbTexture", "FbRenderbuffer", "DepthFunc", "CullFace", "BlendEquation", "BindRenderbuffer", "RbStorage", "PixelStore", "Attach", "Link", "Compile",
                        "DeleteShader", "Clear", "VertexAttrib4f", "Vblank", "Triple", "GC", "CopyScreen", "?", "DrawClientMemory", "DrawBuffers" };
                    static const char *no_[] = { "?", "wrap", "V1", "V2", "V3", "V4", "V5", "F1", "F4", "F6", "I1F", "I2", "I1", "I4F", "Uniform4fv", "VertexAttrib4fv" };
                    static const char *no2_[] = { "DeleteBuffers", "DeleteTextures", "BufferData", "TexImage2D", "ShaderSource", "VertexAttribPointer", "Draw", "Sync", "Swap", "BindAttrib" };
                    char b_[1400]; int o_ = 0, z_, j_; unsigned long long tot_ = 0; for (z_ = 0; z_ < 64; z_++) tot_ += gpt_[z_];
                    o_ += snprintf(b_ + o_, sizeof b_ - (size_t)o_, "GHPERF/5s %llu ms executing, GL thread CPU %ld ms (cache skipped fb %lu buf %lu tex %lu prog %lu attr %lu | cap %lu dm %lu df %lu st %lu va %lu uni %lu; stream draws %lu, full %lu):", tot_ / 1000000ull, gh_cpu_ms(), gc_salt[0], gc_salt[1], gc_salt[2], gc_salt[3], gc_salt[4], gc_salt2[0], gc_salt2[1], gc_salt2[2], gc_salt2[3], gc_salt2[4], gc_salt2[5], st_n, st_no); memset(gc_salt, 0, sizeof gc_salt); memset(gc_salt2, 0, sizeof gc_salt2); st_n = st_no = 0;
                    { char f_[96]; snprintf(f_, sizeof f_, " | draws %lu, mergeable with the previous one %lu", gh_dibs, gh_fusionables); boot_log("GHFUSION/5s%s", f_); gh_dibs = gh_fusionables = 0; }
                    for (j_ = 0; j_ < 14; j_++) { int bz_ = -1; for (z_ = 0; z_ < 64; z_++) if (gpn_[z_] && (bz_ < 0 || gpt_[z_] > gpt_[bz_])) bz_ = z_; if (bz_ < 0) break;
                        {   const char *nm_ = bz_ < 46 ? nf_[bz_] : bz_ >= 48 ? ((bz_ - 48) < 16 && (bz_ - 48) >= 14 ? no_[bz_ - 48] : (bz_ - 48 + 16 - 16) >= 0 ? "op" : "?") : "?"; char t_[24];
                            if (bz_ >= 48) { int opn_ = bz_ - 48; /* op numbers mod 16: 14 = UNI4, 15 = ATR4FV, 0 = DELBUF(16), 1 = DELTEX, 2 = BUFDATA, 3 = TEXIMG, 4 = SHSRC, 5 = ATRPTR, 6 = DIBUJO, 7 = SYNC, 8 = SWAP, 9 = BINDATTR */
                                if (opn_ == 14 || opn_ == 15) nm_ = no_[opn_]; else if (opn_ <= 9) nm_ = no2_[opn_]; else { snprintf(t_, sizeof t_, "op%d", opn_); nm_ = t_; } }
                            o_ += snprintf(b_ + o_, sizeof b_ - (size_t)o_, " %s=%llums/%u", nm_, gpt_[bz_] / 1000000ull, gpn_[bz_]); }
                        gpt_[bz_] = 0; gpn_[bz_] = 0; }
                    boot_log("%s", b_); memset(gpt_, 0, sizeof gpt_); memset(gpn_, 0, sizeof gpn_); gpu0_ = a_; } }
            __atomic_store_n(&gh_r, r + c->len, __ATOMIC_RELEASE);
        }
    }
    return NULL;
}
static void gh_hilo_arrancar(void)
{
    gh_buf = (uint8_t *)malloc(GH_TAM);
    if (!gh_buf) { boot_log("GLHILO: sin memoria para la cola: todo directo"); gh_on = 0; return; }
    pthread_create(&gh_th, NULL, gh_hilo, NULL);
}
