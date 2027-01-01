/* r36s_plat.c — R36S (aarch64 Linux, PortMaster) pieces that the Vita gets from its system: SDL2 start-up, the pad
 * (SDL game controller -> SceCtrlData, as boot_shims_input.c reads it) and the quit hotkey. Audio is in xdsound.c (B3_R36S).
 * Built only by tools/r36s/build.py, next to the Mac bench's plat.h (XB_HOST) with B3_R36S. */
#include <SDL.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "plat.h"
extern void boot_log(const char *, ...);

/* boot_shims_input.c adds the Mac window's keyboard (boot_shims_ventana.c): not built here */
uint32_t xk_host_teclas;
uint8_t xk_host_lx = 128, xk_host_ly = 128;
void xb_ventana_pulso(void) {}

static int sdl_estado;      /* 0 not started, 1 ok, -1 failed */
#define R36S_MANDOS 4
static SDL_GameController *mandos[R36S_MANDOS];      /* every connected pad is read and merged (built-in pad, external pads) */
static volatile uint32_t pad_botones;
static volatile uint8_t pad_lx = 128, pad_ly = 128, pad_rx = 128, pad_ry = 128;
static volatile uint8_t pad_l2, pad_r2;
static volatile unsigned pad_extra;      /* 1 Black, 2 White, 4 L3, 8 R3: Xbox buttons the Vita lacks */

/* ---- CPU profiler (diagnostic): touch gamedata/prof.on -> 20 s of SIGPROF samples at 1 kHz of process CPU time; writes
 * /tmp/prof_samples.txt ("<pc hex> <tid>" per sample) and /tmp/prof_maps.txt, then deletes prof.on. Read with the skill's
 * scripts/profile_report.py self <unstripped binary> /tmp/prof_samples.txt --maps /tmp/prof_maps.txt ---- */
#include <signal.h>
#include <sys/time.h>
#include <sys/syscall.h>
#include <ucontext.h>
#include <unistd.h>
#include <pthread.h>
#include <dirent.h>
#include <time.h>
#define PROF_N 262144
static uint64_t prof_pc[PROF_N], prof_lr[PROF_N]; static uint32_t prof_tid[PROF_N]; static volatile unsigned prof_n; static volatile int prof_on;
static void prof_senal(int sig, siginfo_t *si, void *uc_)
{
    ucontext_t *uc = (ucontext_t *)uc_; unsigned i; (void)sig; (void)si;
    if (!prof_on) return;
    i = __sync_fetch_and_add(&prof_n, 1u); if (i >= PROF_N) return;
#if defined(__aarch64__)
    prof_pc[i] = uc->uc_mcontext.pc; prof_lr[i] = uc->uc_mcontext.regs[30];
#else
    prof_pc[i] = uc->uc_mcontext.arm_pc; prof_lr[i] = uc->uc_mcontext.arm_lr;
#endif
    prof_tid[i] = (uint32_t)syscall(SYS_gettid);
}
static void *prof_hilo(void *p)
{
    (void)p;
    for (;;) {
        sleep(1);
        {   int pared = access("profwall.on", F_OK) == 0;
        if (!pared && access("prof.on", F_OK) != 0) continue;
        {   struct sigaction sa; struct itimerval it; FILE *f; unsigned i, n; char b[512];
            memset(&sa, 0, sizeof sa); sa.sa_sigaction = prof_senal; sa.sa_flags = SA_SIGINFO | SA_RESTART; sigaction(SIGPROF, &sa, NULL);
            prof_n = 0; prof_on = 1;
            if (!pared) {
                memset(&it, 0, sizeof it); it.it_interval.tv_usec = 1000; it.it_value.tv_usec = 1000; setitimer(ITIMER_PROF, &it, NULL);
                boot_log("PROF: muestreo de CPU durante 20 s");
                sleep(20);
                memset(&it, 0, sizeof it); setitimer(ITIMER_PROF, &it, NULL);
            } else {      /* wall clock: every thread of the process every 2 ms, running or blocked (pc + lr: who called the wait) */
                pid_t yo = (pid_t)syscall(SYS_gettid), pid = getpid(); struct timespec ts; long t0;
                boot_log("PROF: muestreo de tiempo real (todos los hilos, cada 2 ms) durante 20 s");
                clock_gettime(CLOCK_MONOTONIC, &ts); t0 = (long)ts.tv_sec;
                for (;;) {
                    DIR *d = opendir("/proc/self/task"); struct dirent *e;
                    if (d) { while ((e = readdir(d)) != NULL) { pid_t t = (pid_t)atoi(e->d_name); if (t > 0 && t != yo) syscall(SYS_tgkill, pid, t, SIGPROF); } closedir(d); }
                    usleep(2000);
                    clock_gettime(CLOCK_MONOTONIC, &ts); if ((long)ts.tv_sec - t0 >= 20 || prof_n >= PROF_N) break;
                }
            }
            prof_on = 0; n = prof_n < PROF_N ? prof_n : PROF_N;
            f = fopen("/tmp/prof_samples.txt", "w"); if (f) { for (i = 0; i < n; i++) fprintf(f, "%llx %u %llx\n", (unsigned long long)prof_pc[i], prof_tid[i], (unsigned long long)prof_lr[i]); fclose(f); }
            {   FILE *m = fopen("/proc/self/maps", "r"); f = fopen("/tmp/prof_maps.txt", "w"); if (m && f) { while (fgets(b, sizeof b, m)) fputs(b, f); } if (m) fclose(m); if (f) fclose(f); }
            {   /* thread names, to tell the game, GPU and audio threads apart */
                FILE *t = fopen("/tmp/prof_threads.txt", "w"); unsigned k; uint32_t vistos[64]; unsigned nv = 0;
                for (i = 0; i < n && t; i++) { for (k = 0; k < nv && vistos[k] != prof_tid[i]; k++); if (k == nv && nv < 64) { char rt[64], nm[64] = ""; FILE *c; vistos[nv++] = prof_tid[i]; snprintf(rt, sizeof rt, "/proc/self/task/%u/comm", prof_tid[i]); c = fopen(rt, "r"); if (c) { if (fgets(nm, sizeof nm, c)) nm[strcspn(nm, "\n")] = 0; fclose(c); } fprintf(t, "%u %s\n", prof_tid[i], nm); } }
                if (t) fclose(t); }
            boot_log("PROF: %u muestras en /tmp/prof_samples.txt", n);
            remove("prof.on"); remove("profwall.on");
        } }
    }
    return NULL;
}

static void abrir_mandos(void);
int r36s_sdl_iniciar(void)
{
    if (sdl_estado) return sdl_estado;
    { static int pi_; if (!pi_) { pthread_t th_; pi_ = 1; pthread_create(&th_, NULL, prof_hilo, NULL); pthread_detach(th_); } }
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_EVENTS) != 0) { boot_log("R36S: SDL_Init falló: %s", SDL_GetError()); sdl_estado = -1; return -1; }
    SDL_GameControllerEventState(SDL_ENABLE);
    sdl_estado = 1;
    abrir_mandos();      /* detect label-mapped pads (e.g. GO-Super Gamepad) before ctl_cargar() runs */
    return 1;
}

/* (11-dic) Vulkan: controllers and events only; the Vulkan driver presents through VK_KHR_display */
int r36s_sdl_iniciar_sin_video(void)
{
    if (sdl_estado) return sdl_estado;
    { static int pi_; if (!pi_) { pthread_t th_; pi_ = 1; pthread_create(&th_, NULL, prof_hilo, NULL); pthread_detach(th_); } }
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");      /* no SDL window: without this SDL drops the pad events */
    if (SDL_Init(SDL_INIT_GAMECONTROLLER | SDL_INIT_EVENTS) != 0) { boot_log("R36S: SDL_Init (sin vídeo) falló: %s", SDL_GetError()); sdl_estado = -1; return -1; }
    SDL_GameControllerEventState(SDL_ENABLE);
    sdl_estado = 1;
    abrir_mandos();
    return 1;
}

static int pad_etiqueta, mandos_abiertos;
int r36s_pad_por_etiqueta(void)
{
    if (sdl_estado == 1 && !mandos_abiertos) abrir_mandos();
    return pad_etiqueta;
}
static void abrir_mandos(void)
{
    int i, k;
    mandos_abiertos = 1;
    for (k = 0; k < R36S_MANDOS; k++) if (mandos[k] && !SDL_GameControllerGetAttached(mandos[k])) { SDL_GameControllerClose(mandos[k]); mandos[k] = NULL; }
    for (i = 0; i < SDL_NumJoysticks(); i++) {
        SDL_JoystickID id; int ya = 0;
        if (!SDL_IsGameController(i)) continue;
        id = SDL_JoystickGetDeviceInstanceID(i);
        for (k = 0; k < R36S_MANDOS; k++) if (mandos[k] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(mandos[k])) == id) ya = 1;
        if (ya) continue;
        for (k = 0; k < R36S_MANDOS && mandos[k]; k++) {}
        if (k == R36S_MANDOS) break;
        mandos[k] = SDL_GameControllerOpen(i);
        if (mandos[k]) {
            const char *nm = SDL_GameControllerName(mandos[k]);
            boot_log("R36S: mando %d %s", k, nm ? nm : "?");
            if (nm && strstr(nm, "GO-Super")) {
                pad_etiqueta = 1;
                boot_log("R36S: mando %s mapea por etiqueta (a:b1, b:b0): swap_abxy por defecto ON", nm);
            }
        }
    }
}

/* the axis of all pads with the largest deflection, -32768..32767 -> 0..255 (centre 128) */
static int eje_crudo(SDL_GameControllerAxis a)
{
    int k, m = 0;
    for (k = 0; k < R36S_MANDOS; k++) if (mandos[k]) { int v = SDL_GameControllerGetAxis(mandos[k], a); if ((v < 0 ? -v : v) > (m < 0 ? -m : m)) m = v; }
    return m;
}
static uint8_t eje(SDL_GameControllerAxis a)
{
    int v = eje_crudo(a) / 256 + 128;
    return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}
static int boton(SDL_GameControllerButton b)
{
    int k;
    for (k = 0; k < R36S_MANDOS; k++) if (mandos[k] && SDL_GameControllerGetButton(mandos[k], b)) return 1;
    return 0;
}

volatile int r36s_hudfps_tog;

/* Called once a frame from vglSwapBuffers (the GL thread, which is SDL's video thread). */
void r36s_eventos(void)
{
    SDL_Event e; uint32_t b = 0;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_QUIT) { boot_log("R36S: salir"); exit(0); }
        if (e.type == SDL_CONTROLLERDEVICEADDED || e.type == SDL_CONTROLLERDEVICEREMOVED) abrir_mandos();
        if (getenv("B3_PADLOG")) {      /* B3_PADLOG: raw button events (to check a pad's mapping) */
            if (e.type == SDL_JOYBUTTONDOWN) boot_log("R36S: joy %d boton %d", (int)e.jbutton.which, (int)e.jbutton.button);
            if (e.type == SDL_CONTROLLERBUTTONDOWN) boot_log("R36S: mando %d boton SDL %d", (int)e.cbutton.which, (int)e.cbutton.button);
        }
    }
    { static int ini; if (!ini) { ini = 1; abrir_mandos(); } }
    /* The game reads Vita button names; the Xbox pad's A/B/X/Y sit where the Vita's cross/circle/square/triangle do.
     * SDL reports buttons by position (Xbox layout), so the bottom face button is A = cross. */
    {   /* (11-dic) SWAP A/B X/Y (Settings > Controllers, boot_shims_input.c): muOS reports the face buttons by their label, not their
         * position; swapped, the bottom button is A (cross) again */
        extern int r36s_ctl_swap; int sw_ = r36s_ctl_swap;
        if (boton(sw_ ? SDL_CONTROLLER_BUTTON_B : SDL_CONTROLLER_BUTTON_A)) b |= SCE_CTRL_CROSS;
        if (boton(sw_ ? SDL_CONTROLLER_BUTTON_A : SDL_CONTROLLER_BUTTON_B)) b |= SCE_CTRL_CIRCLE;
        if (boton(sw_ ? SDL_CONTROLLER_BUTTON_Y : SDL_CONTROLLER_BUTTON_X)) b |= SCE_CTRL_SQUARE;
        if (boton(sw_ ? SDL_CONTROLLER_BUTTON_X : SDL_CONTROLLER_BUTTON_Y)) b |= SCE_CTRL_TRIANGLE; }
    if (boton(SDL_CONTROLLER_BUTTON_START)) b |= SCE_CTRL_START;
    if (boton(SDL_CONTROLLER_BUTTON_BACK)) b |= SCE_CTRL_SELECT;
    if (boton(SDL_CONTROLLER_BUTTON_DPAD_UP)) b |= SCE_CTRL_UP;
    if (boton(SDL_CONTROLLER_BUTTON_DPAD_DOWN)) b |= SCE_CTRL_DOWN;
    if (boton(SDL_CONTROLLER_BUTTON_DPAD_LEFT)) b |= SCE_CTRL_LEFT;
    if (boton(SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) b |= SCE_CTRL_RIGHT;
    if (boton(SDL_CONTROLLER_BUTTON_LEFTSHOULDER)) b |= SCE_CTRL_LTRIGGER;
    if (boton(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) b |= SCE_CTRL_RTRIGGER;
    pad_lx = eje(SDL_CONTROLLER_AXIS_LEFTX); pad_ly = eje(SDL_CONTROLLER_AXIS_LEFTY);
    pad_rx = eje(SDL_CONTROLLER_AXIS_RIGHTX); pad_ry = eje(SDL_CONTROLLER_AXIS_RIGHTY);
    pad_l2 = (uint8_t)(eje_crudo(SDL_CONTROLLER_AXIS_TRIGGERLEFT) / 128);
    pad_r2 = (uint8_t)(eje_crudo(SDL_CONTROLLER_AXIS_TRIGGERRIGHT) / 128);
    pad_extra = (pad_l2 > 64 ? 1u : 0u) | (pad_r2 > 64 ? 2u : 0u)
              | (boton(SDL_CONTROLLER_BUTTON_LEFTSTICK) ? 4u : 0u) | (boton(SDL_CONTROLLER_BUTTON_RIGHTSTICK) ? 8u : 0u);
    {   /* (21-dic) Select + R2 toggles the on-screen FPS counter (vgl_gles.c); suppresses R2 (White/change music) while combo is held. Off: B3_SIN_HOTKEY_FPS=1 */
        extern volatile int r36s_hudfps_tog; static int combo_ant_, off_hk_ = -1;
        int combo_ = (b & SCE_CTRL_SELECT) && (pad_extra & 2u);
        if (off_hk_ < 0) off_hk_ = getenv("B3_SIN_HOTKEY_FPS") != 0;
        if (!off_hk_) {
            if (combo_ && !combo_ant_) r36s_hudfps_tog++;
            if (combo_) pad_extra &= ~2u;
        }
        combo_ant_ = combo_;
    }
    { static uint32_t pb_; static unsigned nl_; if (b != pb_ && nl_++ < 200) boot_log("R36S: botones %X", b); pb_ = b; }
    pad_botones = b;
}

int sceCtrlSetSamplingMode(int m) { (void)m; return 0; }
int sceCtrlPeekBufferPositive(int port, SceCtrlData *p, int n)
{
    (void)port; (void)n;
    memset(p, 0, sizeof *p);
    p->buttons = pad_botones;
    p->lx = pad_lx; p->ly = pad_ly; p->rx = pad_rx; p->ry = pad_ry;
    return 1;
}
/* ---- Vita-only pieces the shared GL/kernel code still names. They are never reached here, or are harmless no-ops: ----
 * - the GL command ring (glring.c) is off: rg_arrancar() returns 0, "ring not running";
 * - the video upload (glring.c: NV12 -> GL texture) needs a video decoder the R36S build does not have yet;
 * - kernel semaphores are only used by the Vita's video-copy thread, which starts only with a Vita flag file. */
uint32_t gp_vh;
unsigned long long plat_cnt_f;      /* plat.h: frequency of the ARM generic timer (cntfrq_el0) */
unsigned long long plat_t0_us;      /* plat.h: origen del reloj del proceso */
char b3_intro_msj[256];
void *b3_intro_ultimo;
void xb_diag_pausa(const char *fn, uint32_t jug) { (void)fn; (void)jug; }
int rg_arrancar(void) { return 0; }
void rg_video_ligar(const void *nv12, int w, int h) { (void)nv12; (void)w; (void)h; }
SceUID sceKernelCreateSema(const char *nombre, unsigned attr, int init, int max, void *opt) { (void)nombre; (void)attr; (void)init; (void)max; (void)opt; return -1; }
int sceKernelSignalSema(SceUID id, int n) { (void)id; (void)n; return -1; }
int sceKernelWaitSema(SceUID id, int n, unsigned *timeout) { (void)id; (void)n; (void)timeout; return -1; }

/* R36S: L1/R1 are the Xbox triggers (brake, accelerate) as on the Vita; L2 = Black (look back), R2 = White (change music),
 * stick clicks = L3/R3. Read by boot_shims_input.c (B3_R36S). */
unsigned r36s_extras(void) { return pad_extra; }

/* Half-rate flag (CB3Game+0x2E1EE, Xbox: D_004D5730+0x2E1EE): 1 = crash/takedown/aftertouch mode (30 fps, 2 ticks/frame) */
extern uintptr_t xb_base;
int r36s_half_rate_activo(void)
{
    if (!xb_base) return 0;
    return *(volatile uint8_t *)(xb_base + 0x4D5730 + 0x2E1EE);
}
