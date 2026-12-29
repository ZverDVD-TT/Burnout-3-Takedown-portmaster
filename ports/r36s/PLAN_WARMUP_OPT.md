# Implementation Plan: Eliminating First-Run & Race-Start Slowdown (Warmup Optimization)

Target: Burnout 3: Takedown PortMaster ports (`R36S` dArkOS RK3326 / Mali-G31, `RG34XX` Knulli H700 / Mali-G31, `MagicX Zero 28` Knulli A53).
Repo: `C:\Users\Manuel\projects\Burnout-3-Takedown-portmaster`

---

## 0. Rules & Constraints (Read First — Do Not Violate)

1. **NEVER run `git commit` or `git push`.** Leave all changes uncommitted in the working tree.
2. **One phase at a time.** Complete, compile, and verify Phase N before editing files for Phase N+1.
3. **Read surrounding lines before every edit** (line numbers are approximate anchors; match exact existing code context).
4. **Every change MUST have an environment-variable off switch** so it can be A/B tested without rebuilding.
5. **No visual quality loss and no default setting changes** (`render_scale=100`, `fps_lock=60`, `aspect=4:3`, OpenGL ES renderer).
6. **Build command (WSL Ubuntu):**
   ```bash
   cd /mnt/c/Users/Manuel/projects/Burnout-3-Takedown-portmaster && \
   python3 tools/r36s/build.py --sin-generar --salida ~/bo3vita-r36s/build -j 16
   ```
   A build succeeds ONLY if output ends with `ok: /home/manuel/bo3vita-r36s/build/burnout3.aarch64`.
7. **Staging & packaging paths (after each verified build):**
   - Copy binary to `C:\Users\Manuel\b3decomp-staging\burnout3.aarch64.new`
   - Copy binary to `C:\Users\Manuel\b3decomp-staging\pm\burnout3decomp\burnout3decomp\burnout3.aarch64` (inside the inner `burnout3decomp/` folder, NOT at the top level of `pm\burnout3decomp\`).
8. **Changelog & lint after each verified phase:**
   - Add an entry at the top of `ports/r36s/CHANGES.md` (Change, Files, Off switch, Measured Evidence).
   - Run:
     ```powershell
     python C:\Users\Manuel\.gemini\config\skills\r36s-port-perf\scripts\pm_lint.py C:\Users\Manuel\b3decomp-staging\pm\burnout3decomp
     ```
     Must report `0 errors, 0 warnings`.
9. **R36S DeviceHub hygiene (after any device session):**
   - Run `C:\Users\Manuel\DeviceHub\devhub.py` from Git Bash with `export MSYS_NO_PATHCONV=1` (via `.sh` files, never raw PowerShell inline quoting).
   - Wait until `/sys/class/thermal/thermal_zone0/temp` < `55000` (55 °C) before FPS benchmarks.
   - At the end of every device session: kill `burnout3.aarch64`, verify `/roms/ports/burnout3decomp/gamedata/controles.txt` still has defaults (`layout=ps2`, `swap_abxy=0`, `fps_lock=60`, `render_scale=100`, `aspect=4:3`), run `devhub fe r36s start`, and run `devhub release r36s`.
   - Show Manuel every captured screenshot (`shot.ppm` -> PNG).

---

## 1. Upfront Estimates

| Phase | Optimization | Target Warmup Cost Removed | Estimated Gain | Risk | Off Switch |
|---|---|---|---|---|---|
| **1** | Pool `glGenBuffers` & `glGenTextures` in `glhilo.c` | ~300–500 synchronous GL-thread pipeline drains (`OP_SYNC`) during first 15 s of a race | **−2 to −5 s** cumulative stall during race start; eliminates 20–30 ms spikes on new buffers/textures | Very Low | `B3_SIN_POOL_GL=1` |
| **2** | Disable Vita-only SD-card shader veto/dump I/O on `B3_R36S` | 4 synchronous SD-card open/write/close/unlink calls per new vertex shader + leftover `.cg` dump | **−0.5 to −1.5 s** on fresh exFAT SD card first boot/race | Very Low | `B3_VP_VETO=1`, `B3_VPDUMP_CG=1` |
| **3** | Fix `shadercache/` driver key + plain-GLSL caching + safe deferred `glCompileShader` | Eliminates `glCompileShader` on cached runs + caches plain-GLSL native shaders + prevents cross-device binary rejects | **−3 to −8 s** warmup on 2nd+ launches; avoids foreign-driver binary errors | Low–Med | `B3_COMPILAR_YA=1` |
| **4** | Batch uniform location queries + sampler binding into 1 `OP_SYNC` per program | Collapses ~12 synchronous `OP_SYNC` calls (`glGetProgramiv` + 7 `glGetUniformLocation` + 4 samplers) into **1** | **−150 to −300 ms** per shader burst (helps 1st AND 2nd+ runs) | Low | `B3_SIN_UNILOC_LOTE=1` |
| **5** | Pre-warm native shaders & cached race programs during idle menu frames (`HSM != race`) | Moves shader compile/link/binary load from the first 10 s of the race into 95 %-idle menu frames | First 10 s of race jumps from ~15–22 fps to full **30–37 fps** (R36S) / **42–58 fps** (RG34XX/Zero 28) immediately | Low–Med | `B3_SIN_PRECALENTAR=1` |
| **6** | Stagger recipe re-compilation + expand R36S texture/VBO caches + fast DXT reciprocal math | Stops all ~100 recipes expiring on the exact same 64th frame; prevents Vita-sized LRU eviction thrash; ~2× faster CPU DXT decode | Removes periodic 64-frame micro-hitch; **−40–60 %** `PICOTEX` CPU decode ms on track streaming | Low | `B3_RECETA_64=1`, `B3_CACHE_VITA=1`, `B3_TEX_ESCALAR=1` |

---

## Phase 1: Pool `glGenBuffers` and `glGenTextures` in `glhilo.c`

### Why
In `src/platform/r36s/glhilo.c` (around lines 286–287), `gh_glGenTextures(1, &id)` and `gh_glGenBuffers(1, &id)` call `gh_sinc_llamar(...)`, which inserts an `OP_SYNC` and blocks the GPU translation thread until the GL thread drains its entire command queue. During race startup (`vbc_obtener`, `ibc_obtener`, `mb_geo`, `gl_textura`), this happens hundreds of times.

### Exact Edits
**File:** `src/platform/r36s/glhilo.c`

1. Read lines 275–295 of `src/platform/r36s/glhilo.c` and locate:
   ```c
   void gh_glGenTextures(GLsizei n, GLuint *r) { if (!gh_activo()) { glGenTextures(n, r); return; } gh_sinc_llamar(S_GENTEX, (uintptr_t)n, (uintptr_t)r, 0, 0, 0, 0, 0, 0); }
   void gh_glGenBuffers(GLsizei n, GLuint *r) { if (!gh_activo()) { glGenBuffers(n, r); return; } gh_sinc_llamar(S_GENBUF, (uintptr_t)n, (uintptr_t)r, 0, 0, 0, 0, 0, 0); }
   ```
2. Replace those two lines with:
   ```c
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
   ```

### Verification (Phase 1)
1. Cross-compile in WSL (`build.py`). Confirm 0 errors/warnings in `glhilo.c`.
2. Deploy to R36S, enter a race, hold accelerate for 20 s, and compare `GLHILO/5s` wait counts (`esperas`) during the first 15 s of the race against `B3_SIN_POOL_GL=1`.
3. Capture race screenshot, verify visuals, log in `ports/r36s/CHANGES.md`, run `pm_lint.py`, and clean up R36S.

---

## Phase 2: Remove Vita-Only SD-Card File I/O During Shader Compilation (`nv2a_vp.inc`)

### Why
In `src/platform/vita/nv2a_vp.inc` (lines 201–249):
1. Lines 201–206 unconditionally dump `.cg` files to `ux0:data/burnout3/` for 6 shaders on `B3_R36S`.
2. Lines 208–248 run the PS Vita `SceGxm` crash-veto system (`vp_compilando.txt`, `vp_ultimo.cg`, `vp_bien.txt`, `sceIoRemove`), performing 4 synchronous SD-card file operations for every newly compiled vertex shader.

### Exact Edits
**File:** `src/platform/vita/nv2a_vp.inc`

1. Read lines 195–255 of `src/platform/vita/nv2a_vp.inc`.
2. Near line 202, gate the `.cg` dump behind `ENV_ON("B3_VPDUMP_CG")`:
   - Find:
     ```c
     #ifdef B3_R36S
         if (ln && (hash == 0x50538C96u || hash == 0x929A8D0Fu || hash == 0x76C3A05Fu || hash == 0x4A2C6BCDu || hash == 0x13346D86u || hash == 0x44D0D7A6u)) {      /*DIAG (10-dic): sources of the programs still emulated, to write their native variants */
     ```
   - Replace with:
     ```c
     #ifdef B3_R36S
         if (ln && ENV_ON("B3_VPDUMP_CG") && (hash == 0x50538C96u || hash == 0x929A8D0Fu || hash == 0x76C3A05Fu || hash == 0x4A2C6BCDu || hash == 0x13346D86u || hash == 0x44D0D7A6u)) {      /*DIAG: opt-in dump (B3_VPDUMP_CG=1) */
     ```
3. Immediately after `if (!ln) { boot_log("GPUVP programa %08X: no cabe el shader", hash); free(src); vpg_fallo++; return 0; }` (line 207), add:
   ```c
   #ifdef B3_R36S
       if (!ENV_ON("B3_VP_VETO")) {
           vs = vpg_compilar(GL_CG_VERTEX_SHADER_EXT, src, "vértices");
           if (!vs) { free(src); vpg_fallo++; return 0; }
           g->vs = vs;
           boot_log("GPUVP programa %08X inicio=%u atributos=%u por flujo=%d constantes=%d defecto=%d OK (shader %d bytes)", hash, inicio, mask, g->nprov, g->nk, g->nd, ln);
           free(src); g->ok = 1; vpg_comp++;
           return g;
       }
   #endif
   ```
   Leave the Vita veto code right below it untouched so `B3_VP_VETO=1` and Vita builds behave identically.

### Verification (Phase 2)
1. Cross-compile in WSL.
2. Delete `/roms/ports/burnout3decomp/gamedata/vp_*.cg`, `vp_bien.txt`, and `vp_compilando.txt` on the R36S, boot and enter a race.
3. Confirm none of those files are re-created, `log.txt` prints normal `GPUVP programa ... OK` lines, log in `ports/r36s/CHANGES.md`, run `pm_lint.py`, and clean up R36S.

---

## Phase 3: Fix `shadercache/` Driver Key, Cache Plain-GLSL Programs, and Safely Defer `glCompileShader` (`vgl_gles.c`)

### Why
In `src/platform/r36s/vgl_gles.c` (lines 694–796):
1. `vgl_glShaderSource` lines 698–706 (plain GLSL shaders like `nat_vs`, `nat_fs`, `nat_vs_i`, `nat_fs_i`, `nat_vs_il`, `nat_fs_il`) return early **without setting `sh[i].src`**, so native track/object programs are never saved in `shadercache/`.
2. `vgl_glLinkProgram` line 757 hashes only shader text without `GL_RENDERER` / `GL_VERSION` or custom `ba[]` attribute bindings. Moving an SD card between different GPUs or driver versions can feed an incompatible binary to `glProgramBinary`.
3. `vgl_glCompileShader` line 737 always calls `glCompileShader(id)` immediately, even when the linked program binary is already cached on disk.

### Exact Edits
**File:** `src/platform/r36s/vgl_gles.c`

1. Read lines 694–796 of `src/platform/r36s/vgl_gles.c`.
2. In `vgl_glShaderSource` (lines 698–712):
   - Replace the `!cg` block:
     ```c
         if (!cg) {      /* plain GLSL: GLES fragment shaders need a default float precision (vitaGL did not; the native track's NATIVO FS failed) */
             int frag = 0, idx = -1;
             for (i = 0; i < sh_n; i++) if (sh[i].id == id) { idx = i; frag = sh[i].tipo == GL_FRAGMENT_SHADER; break; }
             if (frag && s[0] && !strstr(s[0], "precision ")) {
                 const char *v = strstr(s[0], "#version"); size_t ln = strlen(s[0]); char *t2 = (char *)malloc(ln + 64);
                 if (t2) { if (v == s[0]) { const char *nl = strchr(s[0], '\n'); size_t a = nl ? (size_t)(nl - s[0] + 1) : ln; memcpy(t2, s[0], a); strcpy(t2 + a, "precision mediump float;\n"); strcat(t2, s[0] + a); }
                           else { strcpy(t2, "precision mediump float;\n"); strcat(t2, s[0]); }
                           { const char *tt = t2; glShaderSource(id, 1, &tt, NULL); }
                           if (idx >= 0) { free(sh[idx].src); sh[idx].src = strdup(t2); sh[idx].pend = 0; }
                           free(t2); return; }
             }
             glShaderSource(id, 1, s, NULL);
             if (idx >= 0 && s[0]) { free(sh[idx].src); sh[idx].src = strdup(s[0]); sh[idx].pend = 0; }
             return; }
     ```
   - And in line 711 (the Cg branch), also clear `pend`:
     ```c
         for (i = 0; i < sh_n; i++) if (sh[i].id == id) { free(sh[i].src); sh[i].src = strdup(t); sh[i].pend = 0; }
     ```
3. Right after `pc_ahora()` (around line 733), add `pc_semilla_driver()`:
   ```c
   static uint64_t pc_semilla_driver(void)
   {
       static uint64_t s = 0;
       if (!s) {
           uint64_t h = 1469598103934665603ull;
           const char *r = (const char *)glGetString(GL_RENDERER);
           const char *v = (const char *)glGetString(GL_VERSION);
           h = pc_fnv(h, r ? r : "?");
           h = pc_fnv(h, "|");
           h = pc_fnv(h, v ? v : "?");
           s = h ? h : 1ull;
       }
       return s;
   }
   ```
4. Replace `vgl_glCompileShader` (lines 734–738):
   ```c
   void vgl_glCompileShader(GLuint id)
   {   /* Defer compilation until vgl_glLinkProgram needs it on a cache miss.
        * On a shadercache hit, glCompileShader does not run at all.
        * Off switch: B3_COMPILAR_YA=1 */
       static int ya_ = -1;
       if (ya_ < 0) ya_ = getenv("B3_COMPILAR_YA") != 0;
       if (!ya_ && pc_activo()) {
           int i;
           for (i = 0; i < sh_n; i++) {
               if (sh[i].id == id && sh[i].src) { sh[i].pend = 1; return; }
           }
       }
       glCompileShader(id);
   }
   ```
5. In `vgl_glLinkProgram` (lines 757–774):
   - Initialize `uint64_t h = pc_activo() ? pc_semilla_driver() : 1469598103934665603ull;`
   - Replace the hash loop (line 761) so both Cg and plain-GLSL vertex shaders get `"V:"`, fragments get `"F:"`, and custom `ba[]` attribute bindings are hashed too:
     ```c
             for (i = 0; i < n; i++) {
                 int k = -1;
                 for (j = 0; j < sh_n; j++) if (sh[j].id == sa[i]) { k = j; break; }
                 if (k < 0 || !sh[k].src) todos = 0;
                 else {
                     int es_v = (sh[k].tipo == GL_CG_VERTEX_SHADER_EXT || sh[k].tipo == GL_VERTEX_SHADER);
                     h = pc_fnv(h, es_v ? "V:" : "F:");
                     h = pc_fnv(h, sh[k].src);
                 }
             }
             if (todos) {
                 int k_;
                 for (k_ = 0; k_ < ba_n; k_++) if (ba[k_].prog == prog) {
                     char ab_[40]; snprintf(ab_, sizeof ab_, "A%u:%s;", (unsigned)ba[k_].idx, ba[k_].nom);
                     h = pc_fnv(h, ab_);
                 }
             }
     ```
   - Keep line 772 intact (`for (i = 0; i < n; i++) for (j = 0; j < sh_n; j++) if (sh[j].id == sa[i] && sh[j].pend) { glCompileShader(sa[i]); sh[j].pend = 0; }`) — because `sh[j].pend = 0` clears after compiling once, shared fragment shaders compile cleanly on the first cache miss and stay valid for every later program that shares them.

### Verification (Phase 3)
1. Cross-compile in WSL.
2. **Cold test on R36S:** Remove `/roms/ports/burnout3decomp/gamedata/shadercache/*`, launch game, enter race for 20 s. Verify 0 shader compile/link errors in `log.txt`, `.bin` files created in `shadercache/`, screenshot normal.
3. **Warm test on R36S:** Restart game without deleting `shadercache/`, enter race, check `CACHE/` log lines (`hits > 95%`, `pc_fallo == 0`). Compare warmup FPS with `B3_COMPILAR_YA=1`.
4. Log in `ports/r36s/CHANGES.md`, run `pm_lint.py`, and clean up R36S.

---

## Phase 4: Batch Program Link-Check + Uniform Queries + Sampler Bindings into 1 `OP_SYNC` (`glhilo.h`, `glhilo.c`, `nv2a_nativo.inc`)

### Why
Every time `nat_var_prog` or `mb_prog_lote` in `src/platform/vita/nv2a_nativo.inc` creates a program, it runs **12 sequential synchronous `OP_SYNC` round-trips** to the GL thread (`1 × glGetProgramiv`, `7 × glGetUniformLocation`, and `4 × glGetUniformLocation` inside `gl_ligar_muestreadores`). Combining all 12 into a single `S_PROGFIN` synchronous command cuts program-creation stalls by ~90 %.

### Exact Edits
1. **File:** `src/platform/r36s/glhilo.h`
   - Read lines 20–45. Next to `gh_glGetUniformLocation`, add:
     ```c
     int gh_prog_finalizar(GLuint prog, const char *const *names, GLint *locs, int nlocs, int bind_tx);
     ```
2. **File:** `src/platform/r36s/glhilo.c`
   - First check where `gh_glUseProgram`, `gh_glUniform1i`, `gh_glGetIntegerv`, `gh_glGetProgramiv`, and `gh_glGetUniformLocation` are defined in `glhilo.c` (read lines 200–315). Notice `gh_glUseProgram` and `gh_glUniform1i` might be macros or inline functions generated via X-macros or `V1` helpers — read lines 1–260 of `glhilo.c` before writing `gh_prog_finalizar` so you call the exact helper names that exist there!
   - In `enum { S_DIBE, ..., S_INIT };` (around line 261), add `S_PROGFIN` at the end.
   - In `gh_ejecutar_sinc(gh_sinc *s)` (lines 575–598), add:
     ```c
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
     ```
   - Below the `gh_glUseProgram` / `gh_glUniform1i` definitions in `glhilo.c`, implement `gh_prog_finalizar`:
     ```c
     /* Batch GL_LINK_STATUS + N uniform queries + tx0..tx3 sampler binding into 1 OP_SYNC.
      * Off switch: B3_SIN_UNILOC_LOTE=1 */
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
     ```
3. **File:** `src/platform/vita/nv2a_nativo.inc`
   - Read lines 855–866 (`nat_var_prog`) and lines 1488–1497 (`mb_prog_lote`).
   - In `nat_var_prog`, wrap under `#ifdef B3_GLHILO_REC`:
     ```c
     #ifdef B3_GLHILO_REC
         {
             static const char *const u_nm[7] = { "K", "CK", "TS", "FG", "FP", "SC", "ZP" };
             GLint u_loc[7];
             ok = gh_prog_finalizar(p->prog, u_nm, u_loc, 7, 1);
             if (!ok) { boot_log("NATIVO: no enlaza %s con el fragmento %08X", v->nombre, f->clave); return 0; }
             p->lK = u_loc[0]; p->lCK = u_loc[1]; p->lTS = u_loc[2];
             p->lFG = u_loc[3]; p->lFP = u_loc[4]; p->lSC = u_loc[5]; p->lZP = u_loc[6];
         }
     #else
         glGetProgramiv(p->prog, GL_LINK_STATUS, &ok);
         if (!ok) { boot_log("NATIVO: no enlaza %s con el fragmento %08X", v->nombre, f->clave); return 0; }
         p->lK = glGetUniformLocation(p->prog, "K"); p->lCK = glGetUniformLocation(p->prog, "CK"); p->lTS = glGetUniformLocation(p->prog, "TS");
         p->lFG = glGetUniformLocation(p->prog, "FG"); p->lFP = glGetUniformLocation(p->prog, "FP");
         p->lSC = glGetUniformLocation(p->prog, "SC"); p->lZP = glGetUniformLocation(p->prog, "ZP");
         gl_ligar_muestreadores(p->prog);
     #endif
     ```
   - Do the exact same inside `mb_prog_lote` (lines 1490–1495) for `l->prog` (`l->lK`, `l->lCK`, `l->lTS`, `l->lFG`, `l->lFP`, `l->lSC`, `l->lZP`).

### Verification (Phase 4)
1. Cross-compile in WSL.
2. Run on R36S into a race and verify `GLHILO/5s` wait count drops vs `B3_SIN_UNILOC_LOTE=1`, 0 link errors, and sky clouds + car reflections (`tx1`) render normally.
3. Log in `ports/r36s/CHANGES.md`, run `pm_lint.py`, and clean up R36S.

---

## Phase 5: Idle Menu Pre-Warming of Native Shaders & Cached Race Programs (`nv2a_vp.inc`, `nv2a_nativo.inc`, `nv2a_gl.inc`, `nv2a.c`)

### Why
During title/menus (`HSM != 0x567560` race and `HSM != 0x5675C0` pause), the R36S/RG34XX/Zero 28 GPU is ~95 % idle (`ocioso=955ms/s`). Pre-warming vertex shaders and known `(var, fsc_t)` recipe programs during those menu frames moves shader compilation/linking/binary loads OUT of the first 10 seconds of the race.

### Exact Edits
1. **Find `fsv_t` struct** in `src/platform/vita/` (`Select-String -Path 'src\platform\vita\*' -Pattern 'fsv_t'`). Read that block and add `fsc_t fc;` inside `fsv_t` (ensure `fsc_t` is already defined before `fsv_t`).
2. **File:** `src/platform/vita/nv2a_nativo.inc`
   - In `nat_fsv(const fsc_t *c)` (line 834): store `f->fc = *c;` right after `f->clave = cl;`.
   - Near `nat_var_prog` (line 844), add persistent manifest tracking (`gamedata/shadercache/manifest.bin` — remember CWD on R36S/RG34XX is `gamedata/`, so relative `"shadercache/manifest.bin"` puts it cleanly inside `gamedata/shadercache/`!):
     ```c
     #ifdef B3_R36S
     typedef struct { int32_t var; fsc_t fc; } nat_man_t;
     #define NAT_MAN_MAX 512
     static nat_man_t nat_man[NAT_MAN_MAX];
     static int nat_man_n, nat_man_cargado, pre_en;

     static void nat_man_cargar_si(void)
     {
         FILE *f;
         if (nat_man_cargado) return;
         nat_man_cargado = 1;
         f = fopen("shadercache/manifest.bin", "rb");
         if (f) {
             nat_man_n = (int)fread(nat_man, sizeof(nat_man_t), NAT_MAN_MAX, f);
             fclose(f);
         }
     }

     static void nat_man_registrar(int var, const fsc_t *fc)
     {
         int i; FILE *f; nat_man_t m;
         if (pre_en || var < 0 || var >= NAT_VAR_N) return;
         nat_man_cargar_si();
         for (i = 0; i < nat_man_n; i++) {
             if (nat_man[i].var == var && !memcmp(&nat_man[i].fc, fc, sizeof *fc)) return;
         }
         if (nat_man_n >= NAT_MAN_MAX) return;
         m.var = (int32_t)var; m.fc = *fc;
         nat_man[nat_man_n++] = m;
         f = fopen("shadercache/manifest.bin", "ab");
         if (f) { fwrite(&m, sizeof m, 1, f); fclose(f); }
     }
     #endif
     ```
   - Call `#ifdef B3_R36S\n nat_man_registrar(var, &f->fc);\n#endif` inside `nat_var_prog` right before `return p;`.
   - Right after `nat_var_prog`, add `nat_precalentar_paso(void)`:
     ```c
     static void nat_precalentar_paso(void)
     {
     #ifdef B3_R36S
         static int off_ = -1, hecho = 0, vi = 0, mi = 0;
         unsigned long long t0;
         if (off_ < 0) off_ = getenv("B3_SIN_PRECALENTAR") != 0;
         if (off_ || hecho || gl_estado <= 0 || gl_frames < 90u) return;
         {   uint32_t hsm = RD32(0x567534u);
             if (hsm == 0x567560u || hsm == 0x5675C0u || hsm == 0u) return; }
         t0 = sceKernelGetProcessTimeWide();
         /* Step 1: compile 1 native vertex shader per idle menu frame (even on cold installs) */
         while (vi < NAT_VAR_N) {
             nat_var_t *v = &nat_var[vi++];
             if (!v->ok && v->src) {
                 v->vs = vpg_compilar(GL_CG_VERTEX_SHADER_EXT, v->src, v->nombre);
                 v->ok = v->vs ? 1 : -1;
                 return;
             }
         }
         /* Step 2: pre-warm up to 2 cached/recorded (var, fsc_t) programs per idle frame (< 6 ms budget) */
         nat_man_cargar_si();
         pre_en = 1;
         while (mi < nat_man_n) {
             const nat_man_t *m = &nat_man[mi++];
             fsv_t *f;
             if (m->var < 0 || m->var >= NAT_VAR_N) continue;
             f = nat_fsv(&m->fc);
             if (f) (void)nat_var_prog(m->var, f);
             if (sceKernelGetProcessTimeWide() - t0 > 6000ull || (mi & 1) == 0) break;
         }
         pre_en = 0;
         if (mi >= nat_man_n) {
             hecho = 1;
             boot_log("PRECALENTAR: %d programas nativos listos en menús", nat_man_n);
         }
     #endif
     }
     ```
3. **File:** `src/platform/vita/nv2a.c`
   - Near line 498 (with `static void nat_ffl_vaciar(void);`), add:
     ```c
     static void nat_precalentar_paso(void);
     ```
   - In the `#else` block near line 1280, add:
     ```c
     static void nat_precalentar_paso(void) {}
     ```
4. **File:** `src/platform/vita/nv2a_gl.inc`
   - Read lines 1060–1157 to find the end of `nv2a_gl_flip_i(void)`.
   - Right after `vglSwapBuffers(GL_TRUE);` (before leaving `nv2a_gl_flip_i`), call:
     ```c
     nat_precalentar_paso();
     ```

### Verification (Phase 5)
1. Cross-compile in WSL.
2. **Run 1:** Boot on R36S, enter race for 30 s, kill game -> verify `gamedata/shadercache/manifest.bin` exists (`> 0` bytes).
3. **Run 2:** Boot on R36S, wait ~10 s on title/menus -> verify `log.txt` prints `PRECALENTAR: <N> programas nativos listos en menús` and menus stay at `30.0 fps`. Then enter race and verify **first 10 s FPS** (`B3_FPSLOG=1`) vs `B3_SIN_PRECALENTAR=1`, with 0 `NATIVO: fragmento` / `NATIVO: sombreador` compiles during the race start.
4. Log in `ports/r36s/CHANGES.md`, run `pm_lint.py`, and clean up R36S.

---

## Phase 6: Stagger Recipe Refresh, Expand R36S Caches, and Optimize DXT Decode

### Exact Edits
1. **Stagger 64-frame recipe TTL (`src/platform/vita/nv2a_nativo.inc`, around lines 1848–1850):**
   - Replace:
     ```c
     if (rc_on) { rc = &nat_rc[e - nat_rec];
         if (rc->ok == 1 && gl_frames_diag() - rc->gen < 64u && nat_rc_dibujar(r, e, rc, (int)e->var)) { nat_rc_rapido++; nat_dir_n++; nat_rec_resumen(); return; }
         if (rc->ok == -1 && gl_frames_diag() - rc->gen < 64u) rc = 0; }
     ```
   - With (off switch `B3_RECETA_64=1`):
     ```c
     if (rc_on) {
         static int r64_ = -1;
         unsigned ttl_ = 64u;
         if (r64_ < 0) r64_ = getenv("B3_RECETA_64") != 0;
     #ifdef B3_R36S
         if (!r64_) ttl_ = 128u + ((unsigned)(e - nat_rec) & 63u);
     #endif
         rc = &nat_rc[e - nat_rec];
         if (rc->ok == 1 && gl_frames_diag() - rc->gen < ttl_ && nat_rc_dibujar(r, e, rc, (int)e->var)) { nat_rc_rapido++; nat_dir_n++; nat_rec_resumen(); return; }
         if (rc->ok == -1 && gl_frames_diag() - rc->gen < ttl_) rc = 0;
     }
     ```
2. **Expand texture cache on `B3_R36S` (`src/platform/vita/nv2a_gl.inc`, around lines 125–127 & 573):**
   - Read lines 120–135 and 570–585 of `nv2a_gl.inc`.
   - Under `#ifdef B3_R36S`, set `#define GL_TEX_N 1024`, `static int16_t dc_[2048];` (mask `& 2047u`), and:
     ```c
     #ifdef B3_R36S
     #define GL_TEX_N 1024
     static unsigned gl_tex_max_bytes_f(void) { static unsigned v_; if (!v_) v_ = getenv("B3_CACHE_VITA") ? (56u << 20) : (128u << 20); return v_; }
     #define GL_TEX_MAX_BYTES gl_tex_max_bytes_f()
     #else
     #define GL_TEX_N 384
     #define GL_TEX_MAX_BYTES (56u << 20)
     #endif
     ```
3. **Expand VBO cache on `B3_R36S` (`src/platform/vita/nv2a_vp.inc`, around lines 649–650):**
   - Replace `#define VBC_N 256` / `#define VBC_MAX (10u << 20)` with:
     ```c
     #ifdef B3_R36S
     #define VBC_N 512
     static uint32_t vbc_max_f(void) { static uint32_t v_; if (!v_) v_ = getenv("B3_CACHE_VITA") ? (10u << 20) : (24u << 20); return v_; }
     #define VBC_MAX vbc_max_f()
     #else
     #define VBC_N 256
     #define VBC_MAX (10u << 20)
     #endif
     ```
4. **Replace DXT1/3/5 inner-loop integer divisions (`src/platform/vita/nv2a.c`, lines 146–188):**
   - Read lines 145–190 of `src/platform/vita/nv2a.c`.
   - Add helper macros right before the DXT loop (exact for all valid numerator ranges, verified bit-identical to `/ 3`, `/ 5`, `/ 7`):
     - `DIV3(x)`: `(tex_es_sc ? ((uint32_t)(x) / 3u) : (((uint32_t)(x) * 21846u) >> 16))` (`0 <= x <= 765`)
     - `DIV5(x)`: `(tex_es_sc ? ((uint32_t)(x) / 5u) : (((uint32_t)(x) * 13108u) >> 16))` (`0 <= x <= 1275`)
     - `DIV7(x)`: `(tex_es_sc ? ((uint32_t)(x) / 7u) : (((uint32_t)(x) * 37450u) >> 18))` (`0 <= x <= 1785`)
     where `static int tex_es_sc = -1; if (tex_es_sc < 0) tex_es_sc = ENV_ON("B3_TEX_ESCALAR");`.
   - Use `DIV3`, `DIV5`, `DIV7` inside `pal[2]`, `pal[3]`, `av[1 + i]`.

### Verification (Phase 6)
1. Cross-compile in WSL.
2. Run a 45 s race on cooled R36S (`< 55 °C`) with `B3_FPSLOG=1`.
3. Verify `PICOTEX/10s` decode time decreases, `free -m` leaves > 400 MB free, and screenshots match `B3_TEX_ESCALAR=1 B3_RECETA_64=1 B3_CACHE_VITA=1`.
4. Log in `ports/r36s/CHANGES.md`, run `pm_lint.py` (`0 errors, 0 warnings`), and clean up R36S.

---

## Final Verification Checklist (After Phase 6)

1. Run full A/B benchmark on cooled R36S (`thermal_zone0/temp` < 55 °C) comparing first 15 s of a race (both cold and warm `shadercache/`) with everything enabled vs all off switches:
   `B3_SIN_POOL_GL=1 B3_VP_VETO=1 B3_COMPILAR_YA=1 B3_SIN_UNILOC_LOTE=1 B3_SIN_PRECALENTAR=1 B3_RECETA_64=1 B3_CACHE_VITA=1 B3_TEX_ESCALAR=1`.
2. Confirm `ports/r36s/CHANGES.md` logs every phase with files, off switches, and measured numbers.
3. Confirm `pm_lint.py C:\Users\Manuel\b3decomp-staging\pm\burnout3decomp` outputs `0 errors, 0 warnings`.
4. Confirm `git diff --stat` shows clean uncommitted edits (never commit).
5. Confirm R36S is clean (`burnout3.aarch64` killed, `controles.txt` at defaults, EmulationStation up, `devhub release r36s` done).
