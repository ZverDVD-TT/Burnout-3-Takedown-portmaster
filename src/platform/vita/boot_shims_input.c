/*
 * boot_shims_input.c — mando de la Xbox (XDK: XGetDeviceChanges / XInputOpen / XInputClose / XInputGetState) sobre el mando de la Vita.
 * El juego (fn_001B5B80) pregunta qué mandos se han insertado, abre el del puerto y copia su XINPUT_STATE en el registro del puerto
 * (+8 = número de paquete, +0xC = wButtons, +0xE..+0x15 = botones analógicos A,B,X,Y,Negro,Blanco,GI,GD, +0x16.. = sticks); luego el método
 * de actualización del mando (0x1B5520, código original) los convierte en los flotantes que usa el resto del juego.
 *   Vita → Xbox:  Cruz=A  Círculo=B  Cuadrado=X  Triángulo=Y  L=gatillo izq (freno)  R=gatillo der (acelerador)
 *                 Start=START  Select=BACK  cruceta=DPAD  sticks=sThumb (Y positiva hacia arriba)
 *                 Negro/Blanco: toque en la mitad izquierda/derecha del panel trasero (no se usa de momento)
 */
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "decomp/decomp.h"
#include "xespacio.h"
#ifdef __vita__
#include <psp2/kernel/processmgr.h>
#endif
#ifdef XB_HOST
#include "plat.h"
extern unsigned long long sceKernelGetProcessTimeWide(void);
#endif
extern unsigned long long sceKernelGetProcessTimeWide(void);
#ifdef XB_HOST
/* host: tiempo virtual (16,667 ms por llamada de sondeo) para que el recorrido automático sea reproducible con B3_FPS=0 */
static unsigned long long auto_ahora_virtual(void) { static unsigned long long v; v += 16667ull; return v; }
#define AUTO_AHORA() auto_ahora_virtual()
#else
#define AUTO_AHORA() sceKernelGetProcessTimeWide()
#endif

#ifdef __vita__
#include <psp2/ctrl.h>
#include <psp2/touch.h>
#include <psp2/io/fcntl.h>
#endif
extern void boot_log(const char *fmt, ...);
extern volatile int xk_pad_host_on;      /* Mac: B3_PADSTART pulsa todos los botones durante un instante */
volatile int xk_pad_host_on;
volatile unsigned xk_traza_menu_n;

uint32_t fn_00364151(uint32_t tipo, uint32_t ins, uint32_t ret)      /* XGetDeviceChanges(tipo, &insertados, &retirados) */
{
    static int hecho;
    (void)tipo;
    U32(ins, 0) = hecho ? 0u : 1u;       /* un mando insertado en el puerto 0 la primera vez */
    U32(ret, 0) = 0;
    if (!hecho) { hecho = 1; return 1; }
    return 0;
}

uint32_t fn_00363FC4(uint32_t tipo, uint32_t puerto, uint32_t ranura, uint32_t pars)      /* XInputOpen */
{
    (void)tipo; (void)ranura; (void)pars;
    boot_log("PAD: XInputOpen puerto=%u", puerto);
    return puerto == 0 ? 0x7001u : 0u;
}

uint32_t fn_0036401A(uint32_t h) { (void)h; return 0; }      /* XInputClose */

static int16_t eje(int v) { int r = (v - 128) * 256; return (int16_t)(r > 32767 ? 32767 : r < -32768 ? -32768 : r); }

#if defined(__vita__) || defined(XB_HOST)
static uint32_t botones_virtuales(const char *palabras)
{
    uint32_t botones = 0;
    if (strstr(palabras, "start")) botones |= SCE_CTRL_START;
    if (strstr(palabras, "select")) botones |= SCE_CTRL_SELECT;
    if (strstr(palabras, "cross")) botones |= SCE_CTRL_CROSS;
    if (strstr(palabras, "circle")) botones |= SCE_CTRL_CIRCLE;
    if (strstr(palabras, "square")) botones |= SCE_CTRL_SQUARE;
    if (strstr(palabras, "triangle")) botones |= SCE_CTRL_TRIANGLE;
    if (strstr(palabras, "up")) botones |= SCE_CTRL_UP;
    if (strstr(palabras, "down")) botones |= SCE_CTRL_DOWN;
    if (strstr(palabras, "left")) botones |= SCE_CTRL_LEFT;
    if (strstr(palabras, "right")) botones |= SCE_CTRL_RIGHT;
    if (strstr(palabras, "ltrig")) botones |= SCE_CTRL_LTRIGGER;
    if (strstr(palabras, "rtrig")) botones |= SCE_CTRL_RTRIGGER;
    return botones;
}
#endif

unsigned xk_auto_marca_ms;   /* instante (ms de proceso) en que acaba el vídeo de Criterion = aparece el título; origen de los tiempos de auto.txt */

#ifdef B3_R36S
/* ---------------------------------------------------------------- (11-dic) CONTROL SETTINGS (R36S)
 * The game's Settings > Controllers page has four rows (vibration of pads 1-4, On/Off, saved in the profile at +0x2C..+0x2F). The
 * handhelds have one pad and mostly no rumble motor, so rows 2 and 3 carry the port's control settings and the page's texts are renamed
 * in the loaded text table (r36s_textos_mando, from fn_00020A30): VIBRATION (pad 1), PS2 LAYOUT (On = PS2 buttons, Off = Xbox buttons),
 * SWAP A/B X/Y (for muOS, whose pads report the face buttons by their label), PAD 4 RUMBLE. The choice is also kept in controles.txt
 * (game folder): the first time the profile is applied after start-up its rows are set from the file (a profile not saved since would
 * bring back old values), later applications (leaving the settings page) write the rows to the file.
 * PS2 layout (the PS2 game's: X accelerate, square brake, R1 boost and aftertouch; the Xbox game's: RT, LT, A), only while driving:
 * bottom -> RT, left -> LT, R1 -> A, L1 -> X (look back), top -> Y (camera), right -> B, L2/R2 -> Black/White; menus and the pause
 * menu keep the buttons by position (bottom confirms). Xbox layout: by position everywhere (bottom A, right B, left X, top Y, L1 LT,
 * R1 RT, L2 Black, R2 White).
 * (11-dic) Display settings: Settings > GRAPHICS (a fifth entry of the Settings list, r36s_graficos_*): FPS LOCK (30, 60 default, 90,
 * 120) and RENDER SCALE of the 3D scene in races (50..100 %, steps of 10). Kept in controles.txt (fps_lock, render_scale).
 * B3_FPS_TOPE=30/60/90/120 and B3_ESCALA=50..100 or 0.5..1 override them (tests). */
int r36s_ctl_ps2 = 1, r36s_ctl_swap = 0, r36s_fps_tope = 60, r36s_escala = 100, r36s_aspecto = 0;      /* aspect: 0 4:3, 1 3:2, 2 16:10, 3 16:9, 4 1:1 */
int r36s_blur = 1, r36s_bloom = 0, r36s_refl = 0, r36s_detail = 0;      /* (20-dic) blur: 0 off, 1 on; bloom/refl: 0 high, 1 low, 2 off; detail: 0 high, 1 medium, 2 low */
static const char *const graf_aspectos[5] = { "4:3", "3:2", "16:10", "16:9", "1:1" };
static const char *const graf_hlo[3] = { "high", "low", "off" };
static const char *const graf_hlm[3] = { "high", "medium", "low" };
static const int ctl_topes[5] = { 30, 50, 60, 90, 120 };
extern void xb_graf_set_blur(int on);
extern void xb_graf_set_bloom(int lv);
extern void xb_graf_set_reflejos(int lv);
extern void xb_graf_set_detalle(int lv);
extern uint32_t xk_MmAllocateContiguousMemory(uint32_t tam);
static int graf_env_idx(const char *env, const char *const *tab, int n, int def)
{
    const char *v = getenv(env); int i;
    if (!v || !*v) return def;
    if (v[0] >= '0' && v[0] <= '9') { int k = atoi(v); return k < 0 ? 0 : (k >= n ? n - 1 : k); }
    for (i = 0; i < n; i++) {
        const char *a = v, *b = tab[i];
        while (*a && *b && ((*a | 32) == (*b | 32))) { a++; b++; }
        if (!*b && (*a == 0 || *a == '\n' || *a == '\r' || *a == ' ')) return i;
    }
    return def;
}
static void graf_aplicar_opciones(void)
{
    static int e_init, e_blur = -1, e_bloom = -1, e_refl = -1, e_detail = -1;
    static const char *const onoff[2] = { "off", "on" };
    if (!e_init) {
        e_init = 1;
        e_blur = graf_env_idx("B3_BLUR", onoff, 2, -1);
        e_bloom = graf_env_idx("B3_BLOOM", graf_hlo, 3, -1);
        e_refl = graf_env_idx("B3_REFL", graf_hlo, 3, -1);
        e_detail = graf_env_idx("B3_DETAIL", graf_hlm, 3, -1);
    }
    int bl = e_blur >= 0 ? e_blur : r36s_blur;
    int bm = e_bloom >= 0 ? e_bloom : r36s_bloom;
    int rf = e_refl >= 0 ? e_refl : r36s_refl;
    int dt = e_detail >= 0 ? e_detail : r36s_detail;
    xb_graf_set_blur(bl);
    xb_graf_set_bloom(bm);
    xb_graf_set_reflejos(rf);
    xb_graf_set_detalle(dt);
    boot_log("GRAFICOS: aplicar blur=%s bloom=%s refl=%s detail=%s", bl ? "on" : "off", graf_hlo[bm], graf_hlo[rf], graf_hlm[dt]);
}
int r36s_fps_tope_actual(void)
{
    static int e_ = -2; if (e_ == -2) { const char *v_ = getenv("B3_FPS_TOPE"); e_ = v_ ? atoi(v_) : -1; }
    return e_ > 0 ? e_ : r36s_fps_tope;
}
int r36s_escala_pct(void)
{
    extern int vk_activo(void); static int e_ = -2; int v;
    if (vk_activo()) return 100;      /* the Vulkan path draws at full size */
    if (e_ == -2) { const char *v_ = getenv("B3_ESCALA"); double d_ = v_ ? atof(v_) : -1.0; e_ = d_ <= 0.0 ? -1 : d_ <= 1.0 ? (int)(d_ * 100.0 + 0.5) : (int)d_; }
    v = e_ > 0 ? e_ : r36s_escala;
    return v < 50 ? 50 : v > 100 ? 100 : v;
}
static int ctl_cargado, ctl_aplicado;
static void graficos_textos(uint32_t tabla);
static void ctl_cargar(void);
/* (12-dic) aspect ratio (Settings > GRAPHICS): the game's own 16:9 view (anamorphic, XC_VIDEO_FLAGS, read at start-up) for 3:2, 16:10 and
 * 16:9, its 4:3 view for 4:3 and 1:1; the present trims the sides to the ratio (vgl_gles.c). B3_WIDE=1 forces the 16:9 view */
int r36s_aspecto_actual(void) { ctl_cargar(); return r36s_aspecto; }
int r36s_vista_ancha(void)
{   /* (13-dic) real widescreen: the 16:9 aspect setting starts the game in its own 16:9 view (re-verified on the R36S on 13-dic:
     * menus and races present at normal fps; the 12-dic "presents nothing" note did not reproduce on the current build).
     * The other ratios keep the 4:3 view and crop it: cropping the wide view instead would cut the HUD the game places at
     * the edges of its wide image. B3_SIN_VISTA_ANCHA=1: never wide (the 12-dic behaviour). */
    static int e_ = -2; if (e_ == -2) e_ = getenv("B3_SIN_VISTA_ANCHA") != 0;
    if (e_) return 0;
    if (getenv("B3_WIDE")) return 1;
    return r36s_aspecto_actual() == 3;      /* 3 = 16:9 */
}
static int ctl_parse_clave(const char *buf, const char *clave, const char *const *tab, int n, int def)
{
    const char *q = strstr(buf, clave); size_t kl = strlen(clave); int k;
    if (!q) return def;
    q += kl;
    for (k = n - 1; k >= 0; k--) {
        size_t tl = strlen(tab[k]);
        if (!strncmp(q, tab[k], tl) && (q[tl] == 0 || q[tl] == 10 || q[tl] == 13 || q[tl] == ' ')) return k;
    }
    return def;
}
static void ctl_guardar(void)
{
    FILE *f = fopen("controles.txt", "wb");
    if (f) {
        fprintf(f, "layout=%s\nswap_abxy=%d\nfps_lock=%d\nrender_scale=%d\naspect=%s\nmotion_blur=%s\nbloom=%s\nreflections=%s\ndetail=%s\n",
            r36s_ctl_ps2 ? "ps2" : "xbox", r36s_ctl_swap, r36s_fps_tope, r36s_escala, graf_aspectos[r36s_aspecto],
            r36s_blur ? "on" : "off", graf_hlo[r36s_bloom], graf_hlo[r36s_refl], graf_hlm[r36s_detail]);
        fclose(f);
    }
    boot_log("MANDO: disposición %s, A/B X/Y %s, tope %d fps, escala %d%%, blur=%s bloom=%s refl=%s detail=%s",
        r36s_ctl_ps2 ? "PS2" : "Xbox", r36s_ctl_swap ? "intercambiados" : "por posición", r36s_fps_tope, r36s_escala,
        r36s_blur ? "on" : "off", graf_hlo[r36s_bloom], graf_hlo[r36s_refl], graf_hlm[r36s_detail]);
}
static void ctl_cargar(void)
{
    char b[512]; FILE *f; int n = 0;
    static const char *const onoff[2] = { "off", "on" };
    if (ctl_cargado) return;
    ctl_cargado = 1;
    if ((f = fopen("controles.txt", "rb"))) { n = (int)fread(b, 1, sizeof b - 1, f); fclose(f); }
    if (n > 0) { const char *q_; b[n] = 0; r36s_ctl_ps2 = !strstr(b, "layout=xbox"); r36s_ctl_swap = strstr(b, "swap_abxy=1") != NULL; 
        if ((q_ = strstr(b, "fps_lock="))) { int t_ = atoi(q_ + 9), k_; r36s_fps_tope = t_ == 1 ? 30 : 60; for (k_ = 0; k_ < 5; k_++) if (t_ == ctl_topes[k_]) r36s_fps_tope = t_; }      /* 0/1: the earlier on/off 30 lock */
        if ((q_ = strstr(b, "render_scale="))) { r36s_escala = atoi(q_ + 13); if (r36s_escala < 50 || r36s_escala > 100) r36s_escala = 100; r36s_escala = (r36s_escala + 5) / 10 * 10; if (r36s_escala > 100) r36s_escala = 100; }
        r36s_aspecto = ctl_parse_clave(b, "aspect=", graf_aspectos, 5, 0);
        r36s_blur = ctl_parse_clave(b, "motion_blur=", onoff, 2, 1);
        r36s_bloom = ctl_parse_clave(b, "bloom=", graf_hlo, 3, 0);
        r36s_refl = ctl_parse_clave(b, "reflections=", graf_hlo, 3, 0);
        r36s_detail = ctl_parse_clave(b, "detail=", graf_hlm, 3, 0);
        graf_aplicar_opciones();
        boot_log("MANDO: tope %d fps, escala %d%% (controles.txt)", r36s_fps_tope, r36s_escala); boot_log("MANDO: controles.txt: disposición %s, A/B X/Y %s", r36s_ctl_ps2 ? "PS2" : "Xbox", r36s_ctl_swap ? "intercambiados" : "por posición"); return; }
    {   extern int r36s_pad_por_etiqueta(void);
        const char *cfw = getenv("B3_CFW"); int muos = 0; const char *c;      /* first start: PS2 layout; muOS & GO-Super (dArkOS R36S): swapped */
        for (c = cfw ? cfw : ""; *c; c++) if ((c[0] | 32) == 'm' && (c[1] | 32) == 'u' && (c[2] | 32) == 'o' && (c[3] | 32) == 's') muos = 1;
        r36s_ctl_ps2 = 1; r36s_ctl_swap = muos || r36s_pad_por_etiqueta(); }
    graf_aplicar_opciones();
    ctl_guardar();
}
#define CTL_FOTO 0x400u
static uint8_t ctl_foto[CTL_FOTO]; static int ctl_foto_ok;
/* each pad read. The Controllers page writes its rows into the profile when confirmed (and the game saves the profile: other bytes
 * change too); a profile load rewrites them as well. Told apart by the player's input: rows 2/3 changed after a left/right press in
 * the menus = the player's choice (kept in controles.txt); changed otherwise = a load: back from controles.txt */
static int ctl_lr;      /* left/right pressed in the menus since the rows were last looked at */
static int ctl_dir;     /* the last of them: -1 left, +1 right */
static uint32_t ctl_tabla;      /* the loaded text table */
static uint32_t ctl_tabla_actual(void) { return ctl_tabla; }
/* ---------------------------------------------------------------- (11-dic) Settings > GRAPHICS
 * The Settings list (r36s_settings_list_items, from SettingsMenu_Init fn_00085460) gets a fifth entry, GRAPHICS; choosing it
 * (SettingsMenu_OnEvent fn_000698D0) opens the settings sub-page state (SettingsSubPage_OnEvent fn_00069660) with page 5, which shows
 * the Gameplay page object (GameplayOptions_Init fn_00085110, GameplayOptions_HandleInput fn_00085280) with the 7 GRAPHICS rows:
 * FPS LOCK, RENDER SCALE, ASPECT RATIO, MOTION BLUR, BLOOM, REFLECTIONS, DETAIL.
 * Strings and tables live in a dedicated 4 KB Xbox memory buffer (xk_MmAllocateContiguousMemory); ids 145..166 are repointed
 * (172/173 reused for On/Off); row labels 3..6 point straight into the buffer. Values change at once; Confirm saves, Cancel undoes. */
int r36s_graficos;                    /* the Gameplay page object is showing the GRAPHICS rows */
static uint32_t graf_buf, graf_items, graf_opc[7], graf_filas, graf_lbl[4];
static int graf_ok, graf_lang, graf_tope0, graf_escala0, graf_aspecto0, graf_blur0, graf_bloom0, graf_refl0, graf_detail0;
static const int graf_topes[5] = { 30, 50, 60, 90, 120 };
enum { G_TXT_GRAPHICS = 145, G_TXT_FPS = 146, G_TXT_ESCALA = 147, G_TXT_V0 = 148, G_TXT_HIGH = 164, G_TXT_MED = 165, G_TXT_LOW = 166, G_TXT_50 = 167, G_TXT_ON = 172, G_TXT_OFF = 173 };
enum { LANG_EN = 0, LANG_ES, LANG_NL, LANG_SV, LANG_FR, LANG_DE, LANG_IT, LANG_N };
static const char *const graf_lang_cod[LANG_N] = { "en", "es", "nl", "sv", "fr", "de", "it" };
typedef struct {
    const char *graphics, *fps, *scale, *aspect, *blur, *bloom, *refl, *detail;
    const char *high, *med, *low, *on, *off;
    const char *ctl[4];      /* VIBRATION, PS2 LAYOUT, SWAP A/B X/Y, PAD 4 RUMBLE */
} graf_i18n_t;
static const graf_i18n_t graf_i18n[LANG_N] = {
    /* EN */ { "GRAPHICS", "FPS LOCK", "RENDER SCALE", "ASPECT RATIO", "MOTION BLUR", "BLOOM", "REFLECTIONS", "DETAIL",
               "HIGH", "MEDIUM", "LOW", "On", "Off",
               { "VIBRATION", "PS2 LAYOUT", "SWAP A/B X/Y", "PAD 4 RUMBLE" } },
    /* ES */ { "GRÁFICOS", "LÍMITE FPS", "ESCALA RENDER", "FORMATO", "MOTION BLUR", "RESPLANDOR", "REFLEJOS", "DETALLE",
               "ALTO", "MEDIO", "BAJO", "Sí", "No",
               { "VIBRACIÓN", "CONTROL PS2", "CAMBIAR A/B X/Y", "VIBR. MANDO 4" } },
    /* NL */ { "GRAFISCH", "FPS-LIMIET", "RENDERSCHAAL", "BEELDFORMAAT", "MOTION BLUR", "GLANS", "REFLECTIES", "DETAIL",
               "HOOG", "MIDDEL", "LAAG", "Aan", "Uit",
               { "TRILFUNCTIE", "PS2-INDELING", "WISSEL A/B X/Y", "TRIL PAD 4" } },
    /* SV */ { "GRAFIK", "FPS-GRÄNS", "RENDERSKALA", "BILDFORMAT", "MOTION BLUR", "GLÖD", "REFLEXER", "DETALJ",
               "HÖG", "MEDEL", "LÅG", "På", "Av",
               { "VIBRATION", "PS2-LAYOUT", "BYT A/B X/Y", "VIBR. KONTROLL 4" } },
    /* FR */ { "GRAPHISMES", "LIMITE FPS", "ÉCHELLE RENDU", "FORMAT", "MOTION BLUR", "BLOOM", "REFLETS", "DÉTAIL",
               "ÉLEVÉ", "MOYEN", "BAS", "Oui", "Non",
               { "VIBRATION", "CONFIG PS2", "INVERSER A/B X/Y", "VIBR. MANETTE 4" } },
    /* DE */ { "GRAFIK", "FPS-LIMIT", "RENDERSKALA", "BILDFORMAT", "MOTION BLUR", "BLOOM", "REFLEXIONEN", "DETAILS",
               "HOCH", "MITTEL", "NIEDRIG", "Ein", "Aus",
               { "VIBRATION", "PS2-BELEGUNG", "TAUSCH A/B X/Y", "VIBR. PAD 4" } },
    /* IT */ { "GRAFICA", "LIMITE FPS", "SCALA RENDER", "FORMATO", "MOTION BLUR", "BLOOM", "RIFLESSI", "DETTAGLIO",
               "ALTO", "MEDIO", "BASSO", "Sì", "No",
               { "VIBRAZIONE", "LAYOUT PS2", "SCAMBIA A/B X/Y", "VIBR. PAD 4" } },
};
static unsigned utf8_a_utf16(uint16_t *dst, unsigned max_u16, const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    unsigned k = 0;
    while (*p && k + 1u < max_u16) {
        uint32_t cp;
        if (p[0] < 0x80u) { cp = p[0]; p += 1; }
        else if ((p[0] & 0xE0u) == 0xC0u && p[1]) { cp = ((uint32_t)(p[0] & 0x1Fu) << 6) | (p[1] & 0x3Fu); p += 2; }
        else if ((p[0] & 0xF0u) == 0xE0u && p[1] && p[2]) { cp = ((uint32_t)(p[0] & 0x0Fu) << 12) | ((uint32_t)(p[1] & 0x3Fu) << 6) | (p[2] & 0x3Fu); p += 3; }
        else { cp = '?'; p += 1; }
        dst[k++] = (uint16_t)cp;
    }
    dst[k] = 0;
    return k;
}
static int u16_contiene(uint32_t tabla, unsigned id, const char *ascii)
{
    uint32_t a = *(uint32_t *)xb_ptr(tabla + 4u * id);
    const uint16_t *s; unsigned i, j; size_t al = strlen(ascii);
    if (!a || !al) return 0;
    s = (const uint16_t *)xb_ptr(a);
    for (i = 0; s[i] && i < 200u; i++) {
        for (j = 0; j < al && s[i + j]; j++) {
            uint16_t c = s[i + j], t = (unsigned char)ascii[j];
            if (c >= 'A' && c <= 'Z') c = (uint16_t)(c | 32);
            if (t >= 'A' && t <= 'Z') t = (uint16_t)(t | 32);
            if (c != t) break;
        }
        if (j == al) return 1;
    }
    return 0;
}
static int detectar_idioma(uint32_t tabla)
{
    const char *e = getenv("B3_LANG"); int i;
    if (e && *e) {
        for (i = 0; i < LANG_N; i++) if (!strncmp(e, graf_lang_cod[i], 2)) return i;
    }
    /* Detect from untranslated Global*.bin entries before overwriting 168..173 */
    if (u16_contiene(tabla, 182u, "Hay un problema") || u16_contiene(tabla, 174u, "CONTROLADOR") || u16_contiene(tabla, 172u, "Vibraci")) return LANG_ES;
    if (u16_contiene(tabla, 182u, "Er is een probleem") || u16_contiene(tabla, 175u, "SPRAAK") || u16_contiene(tabla, 172u, "Trilfunctie")) return LANG_NL;
    if (u16_contiene(tabla, 182u, "Spelskivan") || u16_contiene(tabla, 174u, "HANDKONTROLLER") || u16_contiene(tabla, 172u, "Vibrationsl")) return LANG_SV;
    if (u16_contiene(tabla, 174u, "MANETTE") || u16_contiene(tabla, 182u, "disque que vous")) return LANG_FR;
    if (u16_contiene(tabla, 182u, "Problem mit") || u16_contiene(tabla, 182u, "CD-ROM") || u16_contiene(tabla, 182u, "Disk")) return LANG_DE;
    if (u16_contiene(tabla, 182u, "problema con il disco") || u16_contiene(tabla, 182u, "dannegg")) return LANG_IT;
    return LANG_EN;
}
static void graficos_textos(uint32_t tabla)
{
    const graf_i18n_t *L = &graf_i18n[graf_lang];
    const char *s_[23] = {
        L->graphics, L->fps, L->scale, "30", "60", "90", "120",
        "50%", "60%", "70%", "80%", "90%", "100%",
        L->aspect, "4:3", "3:2", "16:10", "16:9", "1:1",
        L->high, L->med, L->low, "50"
    };
    const char *lbl_[4] = { L->blur, L->bloom, L->refl, L->detail };
    uint32_t p, q; unsigned i, k;
    graf_ok = 0;
    if (getenv("B3_SIN_GRAFICOS")) return;
    if (!graf_buf) graf_buf = xk_MmAllocateContiguousMemory(4096u);
    if (!graf_buf) { boot_log("GRAFICOS: sin memoria contigua"); return; }
    p = graf_buf;
    for (i = 0; i < 23u; i++) {
        k = utf8_a_utf16((uint16_t *)xb_ptr(p), 64u, s_[i]);
        *(uint32_t *)xb_ptr(tabla + 4u * (145u + i)) = p; p += 2u * (k + 1u);
    }
    for (i = 0; i < 4u; i++) {
        k = utf8_a_utf16((uint16_t *)xb_ptr(p), 64u, lbl_[i]);
        graf_lbl[i] = p; p += 2u * (k + 1u);
    }
    /* Also place localized Controllers page labels + On/Off (ids 168..173) into graf_buf so long translations never truncate */
    if (!getenv("B3_TEXTOS_ORIGINALES")) {
        const char *c_[6] = { L->ctl[0], L->ctl[1], L->ctl[2], L->ctl[3], L->on, L->off };
        for (i = 0; i < 6u; i++) {
            k = utf8_a_utf16((uint16_t *)xb_ptr(p), 64u, c_[i]);
            *(uint32_t *)xb_ptr(tabla + 4u * (168u + i)) = p; p += 2u * (k + 1u);
        }
    }
    q = (p + 3u) & ~3u;
    graf_items = q; q += 40u;
    graf_opc[0] = q; *(uint32_t *)xb_ptr(q) = G_TXT_V0; *(uint32_t *)xb_ptr(q + 4u) = G_TXT_50; *(uint32_t *)xb_ptr(q + 8u) = G_TXT_V0 + 1u; *(uint32_t *)xb_ptr(q + 12u) = G_TXT_V0 + 2u; *(uint32_t *)xb_ptr(q + 16u) = G_TXT_V0 + 3u; q += 20u;
    graf_opc[1] = q; for (i = 0; i < 6u; i++) *(uint32_t *)xb_ptr(q + 4u * i) = G_TXT_V0 + 4u + i; q += 24u;
    graf_opc[2] = q; for (i = 0; i < 5u; i++) *(uint32_t *)xb_ptr(q + 4u * i) = 159u + i; q += 20u;
    graf_opc[3] = q; *(uint32_t *)xb_ptr(q) = G_TXT_ON; *(uint32_t *)xb_ptr(q + 4u) = G_TXT_OFF; q += 8u;
    graf_opc[4] = q; *(uint32_t *)xb_ptr(q) = G_TXT_HIGH; *(uint32_t *)xb_ptr(q + 4u) = G_TXT_LOW; *(uint32_t *)xb_ptr(q + 8u) = G_TXT_OFF; q += 12u;
    graf_opc[5] = q; *(uint32_t *)xb_ptr(q) = G_TXT_HIGH; *(uint32_t *)xb_ptr(q + 4u) = G_TXT_LOW; *(uint32_t *)xb_ptr(q + 8u) = G_TXT_OFF; q += 12u;
    graf_opc[6] = q; *(uint32_t *)xb_ptr(q) = G_TXT_HIGH; *(uint32_t *)xb_ptr(q + 4u) = G_TXT_MED; *(uint32_t *)xb_ptr(q + 8u) = G_TXT_LOW; q += 12u;
    graf_filas = q; q += 7u * 0x14u;
    if (q > graf_buf + 4096u) { boot_log("GRAFICOS: buffer desbordado (%u)", (unsigned)(q - graf_buf)); return; }
    graf_ok = 1; boot_log("GRAFICOS: entrada GRAPHICS lista (7 filas, lang=%s, buf=%X usado=%u B)", graf_lang_cod[graf_lang], graf_buf, (unsigned)(q - graf_buf));
}
/* SettingsMenu_Init: the list's items (4 x {text, 2 flag bytes} at page +8, count at page +6) -> five, GRAPHICS last; returns the
 * items' address for the list widget (or the page's own if GRAPHICS is off) */
uint32_t r36s_settings_list_items(uint32_t items)
{
    uint32_t i; uint8_t *d;
    if (!graf_ok) return items;
    for (i = 0; i < 32u; i++) *(uint8_t *)xb_ptr(graf_items + i) = *(const uint8_t *)xb_ptr(items + i);
    d = (uint8_t *)xb_ptr(graf_items + 32u); memset(d, 0, 8); *(uint32_t *)d = *(uint32_t *)xb_ptr(ctl_tabla_actual() + 4u * G_TXT_GRAPHICS);
    *(uint16_t *)xb_ptr(items - 2u) = 5;      /* page +6 */
    return graf_items;
}
/* SettingsSubPage_OnEvent: entering page 5 / leaving it (confirm 1, cancel 0) */
void r36s_graficos_entrar(void)
{
    r36s_graficos = graf_ok;
    graf_tope0 = r36s_fps_tope; graf_escala0 = r36s_escala; graf_aspecto0 = r36s_aspecto;
    graf_blur0 = r36s_blur; graf_bloom0 = r36s_bloom; graf_refl0 = r36s_refl; graf_detail0 = r36s_detail;
    boot_log("GRAFICOS: página abierta");
}
void r36s_graficos_salir(int confirmar)
{
    if (!r36s_graficos) return;
    r36s_graficos = 0;
    if (!confirmar) {
        r36s_fps_tope = graf_tope0; r36s_escala = graf_escala0; r36s_aspecto = graf_aspecto0;
        r36s_blur = graf_blur0; r36s_bloom = graf_bloom0; r36s_refl = graf_refl0; r36s_detail = graf_detail0;
        graf_aplicar_opciones();
    }
    ctl_guardar(); boot_log("GRAFICOS: página cerrada (%s)", confirmar ? "confirmada" : "cancelada");
}
static int graf_k_tope(void) { int j, k = 2; for (j = 0; j < 5; j++) if (graf_topes[j] == r36s_fps_tope) k = j; return k; }
/* GameplayOptions_Init: the seven rows (stride 0x14: label text, value, option table, option count, type), built in game memory from the
 * page's two (page +8); the count (page +6) becomes 7. Returns the rows' address for the widget */
uint32_t r36s_graficos_filas(uint32_t pag)
{
    uint32_t t = ctl_tabla_actual(), f = graf_filas, i, r;
    static const uint8_t cnt[7] = { 5, 6, 5, 2, 3, 3, 3 };
    for (r = 0; r < 7u; r++) {
        uint32_t src = pag + 8u + (r == 0u ? 0u : 0x14u);
        for (i = 0; i < 0x14u; i++) *(uint8_t *)xb_ptr(f + r * 0x14u + i) = *(const uint8_t *)xb_ptr(src + i);
        *(uint32_t *)xb_ptr(f + r * 0x14u + 8u) = graf_opc[r];
        *(uint8_t *)xb_ptr(f + r * 0x14u + 0xCu) = cnt[r];
    }
    *(uint32_t *)xb_ptr(f + 0u * 0x14u) = *(uint32_t *)xb_ptr(t + 4u * G_TXT_FPS);
    *(uint32_t *)xb_ptr(f + 1u * 0x14u) = *(uint32_t *)xb_ptr(t + 4u * G_TXT_ESCALA);
    *(uint32_t *)xb_ptr(f + 2u * 0x14u) = *(uint32_t *)xb_ptr(t + 4u * 158u);
    *(uint32_t *)xb_ptr(f + 3u * 0x14u) = graf_lbl[0];
    *(uint32_t *)xb_ptr(f + 4u * 0x14u) = graf_lbl[1];
    *(uint32_t *)xb_ptr(f + 5u * 0x14u) = graf_lbl[2];
    *(uint32_t *)xb_ptr(f + 6u * 0x14u) = graf_lbl[3];
    *(uint16_t *)xb_ptr(pag + 6u) = 7;
    return f;
}
/* the rows' values (option index) */
unsigned r36s_graficos_valor(unsigned fila)
{
    switch (fila) {
    case 0u: return (unsigned)graf_k_tope();
    case 1u: return (unsigned)((r36s_escala - 50) / 10);
    case 2u: return (unsigned)r36s_aspecto;
    case 3u: return r36s_blur ? 0u : 1u;
    case 4u: return (unsigned)r36s_bloom;
    case 5u: return (unsigned)r36s_refl;
    default: return (unsigned)r36s_detail;
    }
}
/* GameplayOptions_HandleInput: left/right on a GRAPHICS row: one step, wrapping, applied at once; returns the new value */
unsigned r36s_graficos_paso(unsigned fila)
{
    int d = ctl_dir < 0 ? -1 : 1;
    switch (fila) {
    case 0u: r36s_fps_tope = graf_topes[(graf_k_tope() + d + 5) % 5]; break;
    case 1u: { int e = r36s_escala + 10 * d; if (e < 50) e = 100; if (e > 100) e = 50; r36s_escala = e; } break;
    case 2u: r36s_aspecto = (r36s_aspecto + d + 5) % 5; break;
    case 3u: r36s_blur = !r36s_blur; break;
    case 4u: r36s_bloom = (r36s_bloom + d + 3) % 3; break;
    case 5u: r36s_refl = (r36s_refl + d + 3) % 3; break;
    default: r36s_detail = (r36s_detail + d + 3) % 3; break;
    }
    graf_aplicar_opciones();
    boot_log("GRAFICOS: tope %d fps, escala %d%%, aspecto %s, blur %s, bloom %s, refl %s, detail %s",
        r36s_fps_tope, r36s_escala, graf_aspectos[r36s_aspecto], r36s_blur ? "on" : "off",
        graf_hlo[r36s_bloom], graf_hlo[r36s_refl], graf_hlm[r36s_detail]);
    return r36s_graficos_valor(fila);
}
/* the profile's four Controllers rows (+0x2C..+0x2F) from the settings, and the settings from them (saved when they change) */
static void ctl_filas_poner(uint8_t *r) { r[1] = (uint8_t)r36s_ctl_ps2; r[2] = (uint8_t)r36s_ctl_swap; }
static void ctl_filas_leer(uint8_t *r)
{
    int p_ = r[1] != 0, w_ = r[2] != 0;      /* rows 1 and 4: pad 1 and pad 4 vibration, the game's own */
    if (p_ != r36s_ctl_ps2 || w_ != r36s_ctl_swap) { r36s_ctl_ps2 = p_; r36s_ctl_swap = w_; ctl_guardar(); }
}
static void ctl_vigilar(unsigned botones)
{
    uint8_t *a = (uint8_t *)xb_ptr(0x4AE560u);
    if (botones & (SCE_CTRL_LEFT | SCE_CTRL_RIGHT)) { static unsigned nl_; uint32_t hsm_ = *(uint32_t *)xb_ptr(0x567534);
        if (nl_++ < 20) boot_log("MANDO: izquierda/derecha (hsm=%X modo=%X)", hsm_, *(uint32_t *)xb_ptr(0x4D4604));
        if (hsm_ != 0x567560u) { ctl_lr = 1; ctl_dir = (botones & SCE_CTRL_LEFT) ? -1 : 1; } }      /* not while driving (steering) */
    if (!ctl_aplicado) return;
    if (ctl_foto_ok && (a[0x2D] != ctl_foto[0x2D] || a[0x2E] != ctl_foto[0x2E])) {
        if (!ctl_lr) { ctl_filas_poner(a + 0x2C); boot_log("MANDO: perfil cargado: filas desde controles.txt"); }
        else ctl_filas_leer(a + 0x2C);
        ctl_lr = 0; }
    memcpy(ctl_foto, a, CTL_FOTO); ctl_foto_ok = 1;
}
void r36s_perfil_mando(uint32_t p)
{
    {   /* DIAG: what changed in the profile since the last pad read */
        const uint8_t *a_ = (const uint8_t *)xb_ptr(0x4AE560u); char b_[600]; int o_ = 0; unsigned i_, nd_ = 0;
        if (ctl_foto_ok) for (i_ = 0; i_ < CTL_FOTO && o_ < 560; i_++) if (a_[i_] != ctl_foto[i_]) { nd_++; if (nd_ <= 40) o_ += snprintf(b_ + o_, sizeof b_ - o_, " %X:%02X>%02X", i_, ctl_foto[i_], a_[i_]); }
        b_[o_] = 0; boot_log("MANDO: perfil cambiado desde la última lectura del mando: %u bytes%s", nd_, b_); }
    uint8_t *r = (uint8_t *)xb_ptr(p + 0x2Cu);
    ctl_cargar();
    boot_log("MANDO: perfil %X aplicado (filas %u %u %u %u)%s", p, r[0], r[1], r[2], r[3], ctl_aplicado ? "" : ", el primero: filas desde controles.txt");
    {   /* the first application (start-up) and any without a left/right press before it (a load): rows from controles.txt */
        int carga_ = !ctl_aplicado || !ctl_lr; ctl_aplicado = 1; ctl_lr = 0;
        if (carga_) { ctl_filas_poner(r); boot_log("MANDO: perfil aplicado: filas desde controles.txt"); return; } }
    ctl_filas_leer(r);
}
/* writes s over the text-table entry i if it fits in the old text's room */
static int ctl_texto(uint32_t tabla, int i, const char *s)
{
    uint32_t a = *(uint32_t *)xb_ptr(tabla + 4u * (uint32_t)i); uint16_t *d; unsigned n = 0, k;
    if (!a) return 0;
    d = (uint16_t *)xb_ptr(a);
    while (d[n] && n < 256u) n++;
    if (strlen(s) > n) return 0;
    for (k = 0; s[k]; k++) d[k] = (uint16_t)(unsigned char)s[k];
    d[k] = 0;
    return 1;
}
void r36s_textos_mando(uint32_t hdr)
{
    uint32_t tabla = *(uint32_t *)xb_ptr(hdr + 0xCu); int n = *(int32_t *)xb_ptr(hdr + 8u);
    if (n < 1000) return;      /* the game's text table (not the short Head*.bin one) */
    ctl_tabla = tabla;
    graf_lang = detectar_idioma(tabla);
    ctl_cargar();
    graficos_textos(tabla);
    /* Fallback in-place replacement only if graf_buf wasn't allocated (e.g. B3_SIN_GRAFICOS=1) */
    if (!graf_ok && !getenv("B3_TEXTOS_ORIGINALES")) {
        const graf_i18n_t *L = &graf_i18n[graf_lang];
        const char *c_[6] = { L->ctl[0], L->ctl[1], L->ctl[2], L->ctl[3], L->on, L->off };
        int i, ok = 0;
        for (i = 0; i < 6; i++) if (ctl_texto(tabla, 168 + i, c_[i])) ok++;
        boot_log("MANDO: textos de la página de mandos cambiados (in-place): %d de 6 (lang=%s)", ok, graf_lang_cod[graf_lang]);
    } else if (graf_ok) {
        boot_log("MANDO: textos de mandos y gráficos localizados (lang=%s)", graf_lang_cod[graf_lang]);
    }
}
#endif
static uint32_t fn_00364026_real(uint32_t h, uint32_t st);
uint32_t fn_00364026(uint32_t h, uint32_t st)      /* XInputGetState: envoltorio con medida (N0/N1) */
{
    extern unsigned long long sceKernelGetProcessTimeWide(void); extern void boot_log(const char *, ...);
    unsigned long long q_ = sceKernelGetProcessTimeWide(); uint32_t r = fn_00364026_real(h, st); q_ = sceKernelGetProcessTimeWide() - q_;
    { static unsigned nq_; if (q_ > 3000ull && nq_++ < 40) boot_log("XINPUT GetState tardó %llu us", q_); }
    return r;
}
static uint32_t fn_00364026_real(uint32_t h, uint32_t st)      /* XInputGetState(handle, XINPUT_STATE *) */
{
    uint16_t bt = 0; uint8_t an[8] = { 0, 0, 0, 0, 0, 0, 0, 0 }; int16_t lx = 0, ly = 0, rx = 0, ry = 0; static uint32_t paquete; int k; int tx_black = 0, tx_white = 0, tx_l3 = 0, tx_r3 = 0;
    (void)h;
    {   /*DIAG*/ static unsigned nx_; extern void boot_log(const char *, ...); if ((++nx_ % 300) == 0) boot_log("DIAGXINPUT n=%u estado=%X", nx_, *(uint32_t *)xb_ptr(0x567534)); }   /*DIAG*/
#if defined(__vita__) || defined(XB_HOST)
    {   static int ini; SceCtrlData p;
        if (!ini) { sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG); ini = 1; }
        { extern unsigned long long sceKernelGetProcessTimeWide(void); unsigned long long a_ = sceKernelGetProcessTimeWide(); sceCtrlPeekBufferPositive(0, &p, 1); a_ = sceKernelGetProcessTimeWide() - a_; { static unsigned na_; if (a_ > 2000ull && na_++ < 20) boot_log("XINPUT sceCtrlPeek tardó %llu us", a_); } }
#ifdef XB_HOST
        {   /* Mac: teclado de la ventana (boot_shims_ventana.c) */ extern uint32_t xk_host_teclas; extern uint8_t xk_host_lx, xk_host_ly; p.buttons |= xk_host_teclas; if (xk_host_lx != 128) p.lx = xk_host_lx; if (xk_host_ly != 128) p.ly = xk_host_ly; }
#endif
        {   /* depuración: ux0:data/burnout3/pad.txt con palabras (start select cross circle square triangle up down left right ltrig rtrig) añade esos botones (mando virtual para pruebas remotas) */
            static unsigned n; static char txt[96]; static int len, resto; static unsigned long long ult_pad_;
            /* pulsación única: sin la palabra "hold" el fichero se consume y los botones se mantienen 5 sondeos (un toque limpio); con "hold" se mantiene mientras exista (comportamiento antiguo) */
            if (resto > 0) { resto--; if (resto == 0) len = 0; }
            else if (n++, sceKernelGetProcessTimeWide() - ult_pad_ >= 1500000ull) { unsigned long long b_ = sceKernelGetProcessTimeWide(); ult_pad_ = b_; SceUID fd = sceIoOpen("ux0:data/burnout3/pad.txt", SCE_O_RDONLY, 0); { static unsigned nb_; unsigned long long d_ = sceKernelGetProcessTimeWide() - b_; if (d_ > 2000ull && nb_++ < 20) boot_log("XINPUT sceIoOpen pad.txt tardó %llu us", d_); } len = 0; if (fd >= 0) { len = sceIoRead(fd, txt, sizeof txt - 1); sceIoClose(fd); if (len < 0) len = 0; } txt[len] = 0;
                if (len > 0 && !strstr(txt, "hold")) { sceIoRemove("ux0:data/burnout3/pad.txt"); resto = 5; } }
            if (len > 0) {
                p.buttons |= botones_virtuales(txt);
                if (strstr(txt, "black")) tx_black = 1;
                if (strstr(txt, "white")) tx_white = 1;
                if (strstr(txt, "l3")) tx_l3 = 1;
                if (strstr(txt, "r3")) tx_r3 = 1;
            }
        }
        {   /* piloto automático: ux0:data/burnout3/auto.txt con líneas "seg_desde_arranque palabras duración_ms" (p. ej. "70 start 700"); evita sincronizar a mano las pruebas */
            static int cargado, nev; static struct { unsigned t0, t1; char w[40]; } ev[32];
            if (!cargado) { char b[1024]; SceUID fd = sceIoOpen("ux0:data/burnout3/auto.txt", SCE_O_RDONLY, 0); int l = 0; cargado = 1;
                if (fd >= 0) { l = sceIoRead(fd, b, sizeof b - 1); sceIoClose(fd); if (l < 0) l = 0; } b[l] = 0;
                { char *q = b; while (*q && nev < 32) { unsigned s = 0, d = 0; char w[40]; int c = 0; if (sscanf(q, "%u %39s %u%n", &s, w, &d, &c) >= 3 && c > 0) { ev[nev].t0 = s * 1000u; ev[nev].t1 = s * 1000u + d; strcpy(ev[nev].w, w); nev++; q += c; } else break; while (*q == '\n' || *q == '\r') q++; } }
                if (nev) boot_log("AUTO: %d eventos de piloto automático", nev); }
            {   /* reglas por estado: líneas "@ESTADO palabras ms" (ESTADO = estado de la máquina del frontend en hex, p. ej. @567A58 start 700): se pulsa cuando ese estado está activo (557E24 == 5); espera 3 s entre pulsaciones de la misma regla */
                static int cargada2, nreg; static struct { unsigned est, dur; char w[40]; unsigned long long hasta, ult, vis; unsigned vest; int hecho; } rg[128];
                if (!cargada2) { char b2[3072]; SceUID fd2 = sceIoOpen("ux0:data/burnout3/auto.txt", SCE_O_RDONLY, 0); int l2 = 0; cargada2 = 1;
                    if (fd2 >= 0) { l2 = sceIoRead(fd2, b2, sizeof b2 - 1); sceIoClose(fd2); if (l2 < 0) l2 = 0; } b2[l2] = 0;
                    { char *q = b2; while (*q && nreg < 128) { unsigned e = 0, d = 0; char w[40]; int c = 0; if (*q == '@' && sscanf(q + 1, "%x %39s %u%n", &e, w, &d, &c) >= 3 && c > 0) { rg[nreg].est = e; rg[nreg].dur = d; strcpy(rg[nreg].w, w); nreg++; q += c + 1; } else { while (*q && *q != '\n') q++; } while (*q == '\n' || *q == '\r') q++; } }
                    if (nreg) boot_log("AUTO: %d reglas por estado", nreg); }
                if (nreg) { unsigned long long ahora = AUTO_AHORA(); int i; uint32_t est = *(uint32_t *)xb_ptr(0x567534), pag = *(uint32_t *)xb_ptr(0x557E24);
                    for (i = 0; i < nreg; i++) { if (est != rg[i].vest) { rg[i].vest = est; rg[i].vis = 0; rg[i].hecho = 0; } { if (!(rg[i].est == 0xFFFFFFu || est == rg[i].est)) rg[i].vis = 0; else if (!rg[i].vis) rg[i].vis = ahora; } { const char *at = strchr(rg[i].w, '@'); if (at && (rg[i].est == 0xFFFFFFu || est == rg[i].est) && ahora < rg[i].vis + (unsigned long long)atoi(at + 1) * 1000000ull) continue; } if ((rg[i].est == 0xFFFFFFu || est == rg[i].est) && !rg[i].hecho && (pag == 5 || rg[i].w[0] == 'p' || !strncmp(rg[i].w, "llama", 5) || strchr(rg[i].w, '!')) && ahora > rg[i].ult + 3000000ull && !rg[i].hasta) { rg[i].hasta = ahora + (unsigned long long)rg[i].dur * 1000ull; rg[i].ult = ahora; { size_t lw_ = strlen(rg[i].w); if (lw_ && rg[i].w[lw_ - 1] == 'x') rg[i].hecho = 1; } boot_log("AUTO: regla @%X -> %s", est, rg[i].w); if (!strncmp(rg[i].w, "poke=", 5)) { unsigned pa = 0, pv = 0; if (sscanf(rg[i].w + 5, "%x,%x", &pa, &pv) == 2) { *(volatile uint8_t *)xb_ptr(pa) = (uint8_t)pv; boot_log("AUTO: poke [%X]=%X", pa, pv); } } if (!strncmp(rg[i].w, "poke32=", 7)) { unsigned pa = 0, pv = 0; if (sscanf(rg[i].w + 7, "%x,%x", &pa, &pv) == 2) { *(volatile uint32_t *)xb_ptr(pa) = pv; boot_log("AUTO: poke32 [%X]=%X", pa, pv); } }
                        if (!strncmp(rg[i].w, "llama=", 6)) { unsigned fa = 0, a0 = 0, a1 = 0, a2 = 0, a3 = 0; int nn = sscanf(rg[i].w + 6, "%x,%x,%x,%x,%x", &fa, &a0, &a1, &a2, &a3); if (nn >= 1) { uint32_t r = XFN(uint32_t (*)(uint32_t, uint32_t, uint32_t, uint32_t), fa)(a0, a1, a2, a3); boot_log("AUTO: llama fn_%08X(%X,%X,%X,%X) = %X", fa, a0, a1, a2, a3, r); } }
                        if (!strncmp(rg[i].w, "salta=", 6)) { unsigned h1 = 0, h2 = 0; extern void fn_000147A0(uint32_t, uint32_t, uint32_t, uint32_t); if (sscanf(rg[i].w + 6, "%x,%x", &h1, &h2) == 2) fn_000147A0(0x567530, h1, h2, 0); } }
                        if (rg[i].hasta) { if (!(rg[i].est == 0xFFFFFFu || est == rg[i].est) || est != rg[i].vest) rg[i].hasta = 0; else if (ahora < rg[i].hasta) { p.buttons |= botones_virtuales(rg[i].w); } else rg[i].hasta = 0; } } }
            }
            if (nev && xk_auto_marca_ms) { unsigned t = (unsigned)(sceKernelGetProcessTimeWide() / 1000u) - xk_auto_marca_ms; int i; for (i = 0; i < nev; i++) if (t >= ev[i].t0 && t < ev[i].t1) {
                p.buttons |= botones_virtuales(ev[i].w); } }
        }
        {   /* el vídeo de carga se omite (video_falso / salto del vídeo): fn_00015290 espera a su final para pasar el modo de juego [0x4D4604] a 0x17 y, sin él, el modo se queda en 2: la pantalla de pausa solo envía "reanudar/reiniciar" al HSM con modo 0x17/0x18/1 (fn_000638D0) y el juego se bloqueaba en la pausa */
            uint32_t hsm_ = *(uint32_t *)xb_ptr(0x567534);
            static unsigned long long t_carga_; uint32_t modo_ = *(uint32_t *)xb_ptr(0x4D4604);
            if ((hsm_ == 0x567560u || hsm_ == 0x5675C0u) && modo_ == 2u) { *(uint32_t *)xb_ptr(0x4D4604) = 0x17u; boot_log("MODO 4D4604: 2 -> 0x17 (vídeo de carga omitido), HSM=%X", hsm_); }
            /* con la carrera ya en marcha (fase 5 del juego, página 6) el modo puede quedarse en 0x18 (pendiente: nadie abre el vídeo de carga omitido); a los 30 s el cargador bloqueante de xkernel.c
             * ejecutaba 600 veces el cargador en plena carrera y el juego se congelaba (REP ENORME en fn_00110EF0). Se da por terminado igual que el modo 2. */
            if ((hsm_ == 0x567560u || hsm_ == 0x5675C0u) && modo_ == 0x18u && *(uint32_t *)xb_ptr(0x4D5778) == 5u && *(uint32_t *)xb_ptr(0x557E24) == 6u) { static unsigned long long t18_; unsigned long long a18_ = (unsigned long long)sceKernelGetProcessTimeWide(); if (!t18_) t18_ = a18_; else if (a18_ > t18_ + 3000000ull) { *(uint32_t *)xb_ptr(0x4D4604) = 0x17u; t18_ = 0; boot_log("MODO 4D4604: 0x18 -> 0x17 (carrera en marcha sin vídeo de carga), HSM=%X", hsm_); } }
            /* reinicio desde la pausa: la recarga pasa por el estado 0x567548 y espera de nuevo el vídeo de carga (que no existe): pasado un rato esperando se da por terminado */
            if (hsm_ == 0x567548u && modo_ == 2u) { unsigned long long ah_ = (unsigned long long)sceKernelGetProcessTimeWide(); if (!t_carga_) t_carga_ = ah_; else if (ah_ > t_carga_ + 4000000ull) { *(uint32_t *)xb_ptr(0x4D4604) = 0x17u; boot_log("MODO 4D4604: 2 -> 0x17 tras esperar el vídeo de carga en 0x567548"); t_carga_ = 0; } }
            else if (hsm_ != 0x567548u) t_carga_ = 0;
        }
#ifdef XB_HOST
        { extern volatile int xb_traza_en_pista; if (xb_traza_en_pista > 600 && getenv("B3_QUIETO")) p.buttons &= ~(unsigned)SCE_CTRL_CROSS; }
#endif
#ifndef XB_HOST
        { extern uint32_t menu_dep_pad(uint32_t); p.buttons = menu_dep_pad(p.buttons); }      /* menú de pruebas (SELECT + L): abierto, el juego no recibe el mando */
#endif
        {   /* (4-dic) pantallas del frontend a medio montar: la fase del menú [0x557E24] pasa por 2 (entrando), 5 (lista para el jugador), 3 (saliendo)...
             * Un ✕ pulsado antes de la fase 5 dejaba el menú colgado (p. ej. «Autoguardado con éxito – CONTINUAR» repetido). Con el juego en el
             * frontend (modo [0x4D4604] = 2) los botones de acción se ignoran hasta que la pantalla lleva 300 ms en la fase 5, y uno que siguiera
             * pulsado desde antes no cuenta hasta soltarlo. Si una pantalla no llega a la fase 5 en 4 s se deja pasar (no bloquear nunca el juego). */
            static unsigned long long t_lista_, t_no_; static unsigned retenidos_;
            const unsigned acc_ = SCE_CTRL_CROSS | SCE_CTRL_CIRCLE | SCE_CTRL_SQUARE | SCE_CTRL_TRIANGLE | SCE_CTRL_START | SCE_CTRL_SELECT;
            unsigned long long ah_ = sceKernelGetProcessTimeWide();
            uint32_t fase_ = *(uint32_t *)xb_ptr(0x557E24), modo_ = *(uint32_t *)xb_ptr(0x4D4604), est_ = *(uint32_t *)xb_ptr(0x567534);
            int menu_ = modo_ == 2u && est_ != 0x567560u && est_ != 0x5675C0u, montada_;
            if (menu_ && fase_ != 5u) { t_lista_ = 0; if (!t_no_) t_no_ = ah_; }
            else { t_no_ = 0; if (!t_lista_) t_lista_ = ah_; }
            montada_ = !menu_ || (t_lista_ && ah_ - t_lista_ >= 300000ull) || (t_no_ && ah_ - t_no_ >= 4000000ull);
            if (!montada_) retenidos_ |= p.buttons & acc_;
            retenidos_ &= p.buttons;      /* soltado: vuelve a contar */
            p.buttons &= montada_ ? ~retenidos_ : ~acc_;
        }
#ifdef B3_R36S
        {   /* DIAG (11-dic) B3_MODOLOG=1: game mode words when they change (to tell racing from the pause menu) */
            static int ml_ = -1; static uint32_t m_[5]; if (ml_ < 0) ml_ = getenv("B3_MODOLOG") != 0;
            if (ml_) { uint32_t n_[5] = { *(uint32_t *)xb_ptr(0x567534), *(uint32_t *)xb_ptr(0x4D4604), *(uint32_t *)xb_ptr(0x557E24), *(uint32_t *)xb_ptr(0x4D5778), *(uint32_t *)xb_ptr(0x4D5730) };
                if (memcmp(n_, m_, sizeof n_)) { memcpy(m_, n_, sizeof n_); boot_log("MODOS hsm=%X modo=%X fase=%X 4D5778=%X 4D5730=%X", n_[0], n_[1], n_[2], n_[3], n_[4]); } } }
#endif
        { static unsigned antes = 0xFFFFFFFFu; if (p.buttons != antes) { boot_log("PAD: sceCtrl botones=%08X t=%llus", p.buttons, (unsigned long long)(sceKernelGetProcessTimeWide() / 1000000u)); antes = p.buttons; } }
#ifndef XB_HOST      /* el panel táctil solo existe en la Vita */
        {   /* panel táctil: zonas = botones de la Xbox que la Vita no tiene. Por defecto: pantalla arriba-izq = Black (mirar atrás), arriba-der = White (cambiar música), abajo-izq = pulsar stick izq (L3), abajo-der = pulsar stick der (R3); panel trasero mitad izq = Black, mitad der = White.
               Se pueden reasignar con ux0:data/burnout3/botones.cfg: líneas "zona=boton" (zonas tl tr bl br rl rr; botones black white l3 r3 a b x y back start ninguno), p. ej. "tl=white" */
            static int ini_, cargado_; static char cfg_[6][12] = { "black", "white", "l3", "r3", "black", "white" };
            SceTouchData td_; int i_, z_;
            if (!ini_) { sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START); sceTouchSetSamplingState(SCE_TOUCH_PORT_BACK, SCE_TOUCH_SAMPLING_STATE_START); ini_ = 1; }
            if (!cargado_) { SceUID fd_ = sceIoOpen("ux0:data/burnout3/botones.cfg", SCE_O_RDONLY, 0); cargado_ = 1;
                if (fd_ >= 0) { char b_[400]; int l_ = sceIoRead(fd_, b_, sizeof b_ - 1), q_; sceIoClose(fd_); if (l_ < 0) l_ = 0; b_[l_] = 0;
                    for (q_ = 0; q_ < 6; q_++) { static const char *z6_[6] = { "tl=", "tr=", "bl=", "br=", "rl=", "rr=" }; char *f_ = strstr(b_, z6_[q_]); if (f_) { int w_ = 0; f_ += 3; while (f_[w_] > ' ' && w_ < 11) { cfg_[q_][w_] = f_[w_]; w_++; } cfg_[q_][w_] = 0; } } } }
            {   int act_[6] = { 0, 0, 0, 0, 0, 0 };
                if (sceTouchPeek(SCE_TOUCH_PORT_FRONT, &td_, 1) > 0)
                    for (i_ = 0; i_ < td_.reportNum; i_++) { int x_ = td_.report[i_].x, y_ = td_.report[i_].y; act_[(y_ < 544 ? 0 : 2) + (x_ < 960 ? 0 : 1)] = 1; }
                if (sceTouchPeek(SCE_TOUCH_PORT_BACK, &td_, 1) > 0)
                    for (i_ = 0; i_ < td_.reportNum; i_++) act_[4 + (td_.report[i_].x < 960 ? 0 : 1)] = 1;
                for (z_ = 0; z_ < 6; z_++) if (act_[z_]) { const char *c_ = cfg_[z_];
                    if (!strcmp(c_, "black")) tx_black = 1; else if (!strcmp(c_, "white")) tx_white = 1; else if (!strcmp(c_, "l3")) tx_l3 = 1; else if (!strcmp(c_, "r3")) tx_r3 = 1;
                    else if (!strcmp(c_, "a")) an[0] = 255; else if (!strcmp(c_, "b")) an[1] = 255; else if (!strcmp(c_, "x")) an[2] = 255; else if (!strcmp(c_, "y")) an[3] = 255;
                    else if (!strcmp(c_, "back")) bt |= 0x0020; else if (!strcmp(c_, "start")) bt |= 0x0010; }
            }
            if (tx_black) an[4] = 255;
            if (tx_white) an[5] = 255;
            if (tx_l3) bt |= 0x0040;
            if (tx_r3) bt |= 0x0080;
        }
#endif
#ifdef B3_R36S
        {   /* R36S (r36s_plat.c): L2 = Black, R2 = White, stick clicks = L3/R3 */
            extern unsigned r36s_extras(void); unsigned x_ = r36s_extras();
            if (x_ & 1u) an[4] = 255; if (x_ & 2u) an[5] = 255; if (x_ & 4u) bt |= 0x0040; if (x_ & 8u) bt |= 0x0080;
        }
        ctl_vigilar(p.buttons);
        {   /* (11-dic) PS2 layout while driving (see the control settings above). Buttons held when the layout changes (race <-> menus,
             * pause) count again only once released: the accelerator held into the pause menu must not confirm there */
            static int antes_ = -1; static unsigned ret_;
            const unsigned fis_ = SCE_CTRL_CROSS | SCE_CTRL_CIRCLE | SCE_CTRL_SQUARE | SCE_CTRL_TRIANGLE | SCE_CTRL_LTRIGGER | SCE_CTRL_RTRIGGER;
            int carrera_ = r36s_ctl_ps2 && *(uint32_t *)xb_ptr(0x567534) == 0x567560u && *(uint32_t *)xb_ptr(0x4D4604) == 0x17u && *(uint32_t *)xb_ptr(0x557E24) == 6u;
            if (carrera_ != antes_) { if (antes_ >= 0) ret_ = p.buttons & fis_; antes_ = carrera_; boot_log("MANDO: disposición %s", carrera_ ? "PS2 de carrera" : "por posición"); }
            ret_ &= p.buttons; p.buttons &= ~ret_;
            if (carrera_) { unsigned b_ = p.buttons & ~fis_;
                if (p.buttons & SCE_CTRL_CROSS) b_ |= SCE_CTRL_RTRIGGER;      /* X: accelerate (RT) */
                if (p.buttons & SCE_CTRL_SQUARE) b_ |= SCE_CTRL_LTRIGGER;     /* square: brake (LT) */
                if (p.buttons & SCE_CTRL_RTRIGGER) b_ |= SCE_CTRL_CROSS;      /* R1: boost, aftertouch (A) */
                if (p.buttons & SCE_CTRL_LTRIGGER) b_ |= SCE_CTRL_SQUARE;     /* L1: look back (X) */
                if (p.buttons & SCE_CTRL_TRIANGLE) b_ |= SCE_CTRL_TRIANGLE;   /* triangle: camera (Y) */
                if (p.buttons & SCE_CTRL_CIRCLE) b_ |= SCE_CTRL_CIRCLE;       /* circle: B */
                p.buttons = b_; }
        }
#endif
        if (p.buttons & SCE_CTRL_UP) bt |= 0x0001;
        if (p.buttons & SCE_CTRL_DOWN) bt |= 0x0002;
        if (p.buttons & SCE_CTRL_LEFT) bt |= 0x0004;
        if (p.buttons & SCE_CTRL_RIGHT) bt |= 0x0008;
        if (p.buttons & SCE_CTRL_START) bt |= 0x0010;
        if (p.buttons & SCE_CTRL_SELECT) bt |= 0x0020;
        if (p.buttons & SCE_CTRL_CROSS) an[0] = 255;
        if (p.buttons & SCE_CTRL_CIRCLE) an[1] = 255;
        if (p.buttons & SCE_CTRL_SQUARE) an[2] = 255;
        if (p.buttons & SCE_CTRL_TRIANGLE) an[3] = 255;
        if (p.buttons & SCE_CTRL_LTRIGGER) an[6] = 255;
        if (p.buttons & SCE_CTRL_RTRIGGER) an[7] = 255;
        lx = eje(p.lx); ly = (int16_t)-eje(p.ly); rx = eje(p.rx); ry = (int16_t)-eje(p.ry);
    }
#else
    if (xk_pad_host_on) { bt = 0x00FF; for (k = 0; k < 8; k++) an[k] = 255; }
    {   /* Mac: /tmp/b3_pad.txt con palabras (start select cross circle square triangle up down left right ltrig rtrig), como el mando virtual de la Vita */
        static unsigned n; static char txt[96]; static int len;
        if ((n++ & 7u) == 0) { FILE *f = fopen("/tmp/b3_pad.txt", "rb"); len = 0; if (f) { len = (int)fread(txt, 1, sizeof txt - 1, f); fclose(f); if (len < 0) len = 0; } txt[len] = 0; }
        if (len > 0) {
            if (strstr(txt, "start")) bt |= 0x10;
            if (strstr(txt, "select")) bt |= 0x20;
            if (strstr(txt, "up")) bt |= 1;
            if (strstr(txt, "down")) bt |= 2;
            if (strstr(txt, "left")) bt |= 4;
            if (strstr(txt, "right")) bt |= 8;
            if (strstr(txt, "cross")) an[0] = 255;
            if (strstr(txt, "circle")) an[1] = 255;
            if (strstr(txt, "square")) an[2] = 255;
            if (strstr(txt, "triangle")) an[3] = 255;
            if (strstr(txt, "ltrig")) an[6] = 255;
            if (strstr(txt, "rtrig")) an[7] = 255;
        }
    }
#endif
    {   static uint32_t ult = 0xFFFFFFFFu, llamadas; uint32_t k2 = bt | ((uint32_t)an[0] << 16) | ((uint32_t)an[7] << 24); static unsigned nlog;
        llamadas++;
        if ((k2 != ult && nlog++ < 60) || llamadas == 1 || (llamadas % 4000) == 0) boot_log("PAD: XInputGetState #%u botones=%04X A=%u B=%u X=%u Y=%u LT=%u RT=%u", llamadas, bt, an[0], an[1], an[2], an[3], an[6], an[7]);
        ult = k2; }
    { static uint16_t prev; static unsigned armed = 1; uint32_t hsm = *(uint32_t *)xb_ptr(0x567534u); if (!bt) armed = 1; if (hsm == 0x00567610u && bt && bt != prev && armed && xk_traza_menu_n == 0) { xk_traza_menu_n = 180; armed = 0; boot_log("RACEPAD buttons=%04X analog=%u/%u/%u/%u", bt, an[0], an[1], an[2], an[3]); } prev = bt; }
    U32(st, 0) = ++paquete;
    U16(st, 4) = bt;
    for (k = 0; k < 8; k++) U8(st, 6 + k) = an[k];
    U16(st, 14) = (uint16_t)lx; U16(st, 16) = (uint16_t)ly; U16(st, 18) = (uint16_t)rx; U16(st, 20) = (uint16_t)ry;
    return 0;
}

/* 0x00364099 — XInputSetState(handle, XINPUT_FEEDBACK *): vibración del mando. La versión del XDK arma una petición USB (InterlockedExchangeAdd sobre estructuras de la pila USB que aquí no
 * existen: cayó con una dirección no alineada al abrirse el menú principal). El mando de la Vita no vibra: se completa al instante (dwStatus = ERROR_SUCCESS) y se señala el evento si lo hay. */
uint32_t fn_00364099(uint32_t h, uint32_t fb)
{
    extern uint32_t xk_NtSetEvent(uint32_t, uint32_t);
    (void)h;
    if (fb) { U32(fb, 0) = 0; if (U32(fb, 4)) xk_NtSetEvent(U32(fb, 4), 0); }
    return 0;
}

