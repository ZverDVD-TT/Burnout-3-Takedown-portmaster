/*
 * plat.h — capa mínima para ejecutar b3boot en el Mac (XB_HOST): las llamadas de hilos/tiempo de la Vita
 * (sceKernel*) se sustituyen por pthread/POSIX con los mismos nombres. En la Vita no hace nada.
 */
#ifndef PLAT_H
#define PLAT_H
#if defined(XB_HOST) && !defined(__vita__)
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

typedef int SceUID;
#include <unistd.h>
#include <sys/stat.h>
typedef struct { int dummy; } SceIoStat;
static inline int sceIoGetstat(const char *r, SceIoStat *st) { const char *q = strstr(r, "burnout3/"); char b[512]; (void)st; snprintf(b, sizeof b, "%s%s", DIR_DATOS, q ? q + 9 : r); return access(b, F_OK) == 0 ? 0 : -1; }
static inline int sceIoRemove(const char *r) { const char *q = strstr(r, "burnout3/"); char b[512]; snprintf(b, sizeof b, "%s%s", DIR_DATOS, q ? q + 9 : r); return unlink(b); }
typedef unsigned SceSize;
#define SCE_KERNEL_CPU_MASK_USER_0 0x10000
#define SCE_KERNEL_CPU_MASK_USER_1 0x20000
#define SCE_KERNEL_CPU_MASK_USER_2 0x40000
#define XK_HILOS 1
/* ficheros de ux0:data/burnout3/ -> DIR_DATOS (mismo código de piloto automático / diagnóstico que la Vita) */
#include <fcntl.h>
#define SCE_O_RDONLY O_RDONLY
#define SCE_O_WRONLY O_WRONLY
#define SCE_O_CREAT O_CREAT
#define SCE_O_TRUNC O_TRUNC
#define SCE_O_APPEND O_APPEND
static inline SceUID sceIoOpen(const char *r, int fl, int modo) { const char *q = strstr(r, "burnout3/"); char b[512]; snprintf(b, sizeof b, "%s%s", DIR_DATOS, q ? q + 9 : r); return open(b, fl, modo ? modo : 0644); }
static inline int sceIoRead(SceUID fd, void *d, unsigned n) { return (int)read(fd, d, n); }
static inline int sceIoWrite(SceUID fd, const void *d, unsigned n) { return (int)write(fd, d, n); }
static inline int sceIoClose(SceUID fd) { return close(fd); }
/* mando de la Vita: en el Mac no hay; botones a 0 (las pulsaciones llegan del piloto automático y de /tmp/b3_pad.txt) */
typedef struct { unsigned buttons; unsigned char lx, ly, rx, ry; } SceCtrlData;
#define SCE_CTRL_SELECT 0x1
#define SCE_CTRL_START 0x8
#define SCE_CTRL_UP 0x10
#define SCE_CTRL_RIGHT 0x20
#define SCE_CTRL_DOWN 0x40
#define SCE_CTRL_LEFT 0x80
#define SCE_CTRL_LTRIGGER 0x100
#define SCE_CTRL_RTRIGGER 0x200
#define SCE_CTRL_TRIANGLE 0x1000
#define SCE_CTRL_CIRCLE 0x2000
#define SCE_CTRL_CROSS 0x4000
#define SCE_CTRL_SQUARE 0x8000
#define SCE_CTRL_MODE_ANALOG 1
#ifdef B3_R36S      /* R36S: el mando real por SDL (src/platform/r36s/r36s_plat.c) */
int sceCtrlSetSamplingMode(int m);
int sceCtrlPeekBufferPositive(int port, SceCtrlData *p, int n);
#else
static inline int sceCtrlSetSamplingMode(int m) { (void)m; return 0; }
static inline int sceCtrlPeekBufferPositive(int port, SceCtrlData *p, int n) { (void)port; (void)n; memset(p, 0, sizeof *p); p->lx = p->ly = p->rx = p->ry = 128; return 1; }
#endif

#define PLAT_MAX 64
static pthread_mutex_t plat_mtx[PLAT_MAX];
static int plat_mtx_n;
static struct { int (*f)(SceSize, void *); void *arg; unsigned n; } plat_th[PLAT_MAX];
static int plat_th_n;

static inline SceUID sceKernelCreateMutex(const char *nombre, unsigned attr, int init, void *opt)
{
    pthread_mutexattr_t a;
    int id = plat_mtx_n++;
    (void)nombre; (void)attr; (void)init; (void)opt;
    pthread_mutexattr_init(&a);
#ifdef B3_R36S
    /* As on the Vita: a mutex is recursive only with SCE_KERNEL_MUTEX_ATTR_RECURSIVE (0x02). Otherwise re-locking by its owner fails
     * at once instead of counting (with a recursive GIL a thread that locked it twice still held it after one unlock and slept with it). */
    pthread_mutexattr_settype(&a, (attr & 0x02u) ? PTHREAD_MUTEX_RECURSIVE : PTHREAD_MUTEX_ERRORCHECK);
#else
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
#endif
    pthread_mutex_init(&plat_mtx[id], &a);
    return id;
}
static inline int sceKernelLockMutex(SceUID id, int n, unsigned *t) { (void)n; (void)t; return pthread_mutex_lock(&plat_mtx[id]); }
static inline int sceKernelTryLockMutex(SceUID id, int n) { (void)n; return pthread_mutex_trylock(&plat_mtx[id]) ? -1 : 0; }
static inline int sceKernelUnlockMutex(SceUID id, int n) { (void)n; return pthread_mutex_unlock(&plat_mtx[id]); }
static inline int sceKernelDelayThread(unsigned us) { usleep(us); return 0; }
static inline unsigned long long sceKernelGetProcessTimeWide(void)      /* unsigned long long, como lo declaran los demás ficheros (en Linux uint64_t es unsigned long) */
{
#if defined(B3_R36S) && defined(__aarch64__)
    {   /* R36S: the ARM generic timer counter read directly (a few ns; clock_gettime through the vDSO was 8% of the GPU thread and 16% of the
         * game thread, called from every yield point). Same origin as before: process start + 1 s. */
        extern unsigned long long plat_t0_us; extern unsigned long long plat_cnt_f;
        unsigned long long c, f = plat_cnt_f, us;
        __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(c));
        if (__builtin_expect(!f, 0)) { __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f)); plat_cnt_f = f; }
        us = (c / f) * 1000000ull + (c % f) * 1000000ull / f;
        if (__builtin_expect(!plat_t0_us, 0)) plat_t0_us = us - 1000000ull;
        return us - plat_t0_us;
    }
#endif
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
#ifdef B3_R36S
    {   /* R36S: tiempo desde el arranque del proceso, como en la Vita. CLOCK_MONOTONIC cuenta desde el arranque del aparato (días): el
         * contador de rendimiento de la Xbox (x733) llegaba a ~1e14 y el juego, que guarda tiempos en float, perdía la precisión (dt de 0 o ~22 ms) */
        extern unsigned long long plat_t0_us; unsigned long long a_ = (unsigned long long)t.tv_sec * 1000000ull + (unsigned long long)t.tv_nsec / 1000ull;
        if (!plat_t0_us) plat_t0_us = a_ - 1000000ull;      /* empieza en 1 s */
        return a_ - plat_t0_us;
    }
#else
    return (unsigned long long)t.tv_sec * 1000000ull + (unsigned long long)t.tv_nsec / 1000ull;
#endif
}
#if defined(B3_R36S) && defined(__aarch64__)
/* B3_FZ=1: FPCR.FZ + DN (flush denormals, default NaN), as a hard-float ARM32 core in RunFast mode; per thread */
static inline void plat_fpcr(void) { if (getenv("B3_FZ")) { unsigned long f; __asm__ volatile("mrs %0, fpcr" : "=r"(f)); f |= (1ul << 24) | (1ul << 25); __asm__ volatile("msr fpcr, %0" :: "r"(f)); } }
#else
static inline void plat_fpcr(void) {}
#endif
static void *plat_entrada(void *p)
{
    plat_fpcr();
    int i = (int)(intptr_t)p;
    plat_th[i].f(plat_th[i].n, plat_th[i].arg);
    return 0;
}
static inline SceUID sceKernelCreateThread(const char *nombre, int (*f)(SceSize, void *), int prio, unsigned pila, unsigned attr, int cpu, void *opt)
{
    int id = plat_th_n++;
    (void)nombre; (void)prio; (void)pila; (void)attr; (void)cpu; (void)opt;
    plat_th[id].f = f;
    return id;
}
static inline int sceKernelStartThread(SceUID id, SceSize n, void *arg)
{
    pthread_t t;
    pthread_attr_t at;
    void *copia = malloc(n ? n : 1);
    if (arg && n) memcpy(copia, arg, n);
    plat_th[id].arg = copia; plat_th[id].n = n;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 4u << 20);
    pthread_create(&t, &at, plat_entrada, (void *)(intptr_t)id);
    pthread_detach(t);
    return 0;
}
static inline int sceKernelExitDeleteThread(int c) { (void)c; pthread_exit(0); return 0; }
#endif
#endif
