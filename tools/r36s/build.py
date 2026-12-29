#!/usr/bin/env python3
"""Builds b3boot for the R36S and other RK3326 handhelds (aarch64 Linux, PortMaster): build/r36s/burnout3.aarch64.

The same code as the Mac bench (tools/host/build.py: verified decomp + boot_lift + shims + core, XB_HOST with plat.h in
place of sceKernel*), cross-compiled with clang for aarch64 and with the R36S pieces from src/platform/r36s:
OpenGL ES 2 through SDL2 (vgl_gles.c, in place of vgl_mac.c), the pad through SDL2 (r36s_plat.c) and SDL2 audio (xdsound.c).
Nothing from the game goes into the binary: like the Mac build, it reads default.xbe at run time (DIR_DATOS = the
current folder; the launcher runs it from the game data folder).

Needs, on Linux (WSL is fine): clang and ld.lld, and an aarch64 sysroot with glibc and the SDL2 and GLES2/EGL
development files (B3_SYSROOT, default ~/bo3vita-r36s/sysroot). Generating faltan.c / ctors.c needs your PAL
default.xbe in assets_extracted/xbox/, as for the Vita build.

Usage: build.py [-j N] [--limpiar] [--solo-compilar] [--sin-generar] [--salida DIR]
  --solo-compilar  compile every source without generating or linking (checks the code without default.xbe)
  --sin-generar    use the files already in DIR/generated (made by tools/decomp/gen_faltan.py, which needs unicorn and capstone)
Without default.xbe: copy tools/r36s/generated/* into DIR/generated and use --sin-generar (what the GitHub pipeline does).
Environment: B3_DEPS (folder made by tools/r36s/fetch_deps.sh, default ~/bo3vita-r36s), B3_SYSROOT, B3_CLANG (clang-18), B3_OPT (-O2)"""
import concurrent.futures, glob, os, re, subprocess, sys

R = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DEPS = os.environ.get("B3_DEPS", os.path.expanduser("~/bo3vita-r36s"))      # made by tools/r36s/fetch_deps.sh
ARMHF = os.environ.get("B3_ARCH") == "armhf"      # B3_ARCH=armhf: 32-bit ARM build (like the Vita), sysroot ~/bo3vita-r36s/sysroot32 -> burnout3.armhf
SYSROOT = os.environ.get("B3_SYSROOT", os.path.join(DEPS, "sysroot32" if ARMHF else "sysroot"))
CLANG = os.environ.get("B3_CLANG", "clang-18")
OPT = os.environ.get("B3_OPT", "-O2")
SALIDA = sys.argv[sys.argv.index("--salida") + 1] if "--salida" in sys.argv else os.path.join(R, "build", "r36s")
SOLO = "--solo-compilar" in sys.argv
B = SALIDA; G = os.path.join(B, "generated"); O = os.path.join(B, "obj")
os.makedirs(G, exist_ok=True); os.makedirs(O, exist_ok=True)
LIBDIR = os.path.join(SYSROOT, "usr/lib/arm-linux-gnueabihf" if ARMHF else "usr/lib/aarch64-linux-gnu")
TARGET = ["--target=arm-linux-gnueabihf", "--sysroot=" + SYSROOT, "-mcpu=cortex-a35", "-mfpu=neon-fp-armv8", "-mfloat-abi=hard", "-marm"] if ARMHF else \
         ["--target=aarch64-linux-gnu", "--sysroot=" + SYSROOT, "-mcpu=cortex-a35"]
FLAGS = [CLANG] + TARGET + [OPT, "-g0", "-fno-pic", "-fno-strict-aliasing", "-ffp-contract=off", "-fno-math-errno", "-Wno-everything", "-D_GNU_SOURCE",
         "-DXB_EN_VITA", "-DXB_ESTATICO", "-DXB_HOST", "-DB3_R36S", '-DDIR_DATOS="./"', '-DDIR_DISCO="./"',
         "-I" + os.path.join(R, "src"), "-I" + os.path.join(R, "src/platform/xbox"), "-I" + os.path.join(R, "src/platform/vita"),
         ] + (["-finstrument-functions-after-inlining"] if os.environ.get("B3_INSTR") else [])      # B3_INSTR=1: the Mac bench's per-function hooks (slow); default: XB_PUNTO yield points as on the Vita
SDL_CFLAGS = ["-I" + os.path.join(SYSROOT, "usr/include/SDL2"), "-D_REENTRANT"]
GL_INC = ["-DB3_GL_MAC", "-I" + os.path.join(R, "src/platform/r36s"), "-I" + os.path.join(R, "src/platform/vita/mac_gl")]
jobs = int(sys.argv[sys.argv.index("-j") + 1]) if "-j" in sys.argv else os.cpu_count() or 8

# 1) generated sources (faltan.c, tabla_fn.c, ctors.c, xb_defsyms.rsp): need default.xbe
asm = os.path.join(G, "host_defsyms.S")
if not SOLO:
    if "--sin-generar" not in sys.argv:      # --sin-generar: generated/ already made elsewhere (gen_faltan.py needs unicorn and capstone)
        subprocess.run([sys.executable, os.path.join(R, "tools/decomp/gen_faltan.py"), G], check=True)
    # 2) xb_espacio (64 MB of game RAM + 8 MB of margin, as on the Mac) and the D_XXXXXXXX aliases, in ELF syntax
    lineas = [".bss", ".globl xb_espacio", ".balign 65536", "xb_espacio:", ".zero 0x4800000"]
    for l in open(os.path.join(G, "xb_defsyms.rsp")):
        m = re.match(r"--defsym=(D_[0-9A-F]+)=xb_espacio\+(0x[0-9A-Fa-f]+)", l.strip())
        if m: lineas += [".globl %s" % m.group(1), ".set %s, xb_espacio + %s" % (m.group(1), m.group(2))]
    nuevo = "\n".join(lineas) + "\n"
    if not os.path.exists(asm) or open(asm).read() != nuevo: open(asm, "w").write(nuevo)

# 3) sources: the Mac bench's list (tools/host/build.py) with the R36S layer in place of vgl_mac.c and the Mac window
V = os.path.join(R, "src/platform/vita")
fuentes = [os.path.join(V, x) for x in ("boot_main.c", "xkernel.c", "boot_prep.c", "xkernel_tabla.c", "nv2a.c")]
fuentes += [os.path.join(V, x) for x in ("boot_adapt_this.c", "boot_opciones.c", "boot_config_ui.c", "parches_tab.c", "nativo.c", "host_simbolos.c", "col_tri.c", "menu_depura.c", "cobertura_tab.c")]
fuentes += [os.path.join(R, "src/platform/r36s", x) for x in ("vgl_gles.c", "r36s_plat.c", "glhilo.c")]
# Vulkan backend (B3_VULKAN=1 at run time): vkgl.c + glslang (GLSL -> SPIR-V), MaliSX2 loaded from the port's vulkan/ folder
GLSLANG = os.environ.get("B3_GLSLANG", os.path.join(DEPS, "glslang"))
VKH = os.path.join(DEPS, "vulkan-headers/include")
if not os.path.isdir(VKH): VKH = os.path.join(R, "third_party/vulkan-headers/include")
fuentes += [os.path.join(R, "src/platform/r36s", x) for x in ("vkgl.c", "vk_glsl.cpp")]
fuentes += [f for f in glob.glob(os.path.join(V, "boot_shims*.c")) if not f.endswith("boot_shims_ventana.c")] + glob.glob(os.path.join(V, "boot_lift/fn_*.c"))
FFMPEG = os.environ.get("B3_FFMPEG", os.path.join(DEPS, "ffmpeg-r36s"))      # minimal static FFmpeg (WMA v2 + ASF): music and DJ (third_party/ffmpeg-9.0.2, scripts like compilar_ffmpeg_wma.sh)
fuentes += [os.path.join(R, "src/platform/xbox/xespacio.c"), os.path.join(R, "src/platform/xbox/xdsound.c"), os.path.join(R, "src/platform/xbox/xwma.c")] + glob.glob(os.path.join(R, "src/decomp/sin_modulo/*.c")) + glob.glob(os.path.join(R, "src/decomp/d3d_nat/*.c"))
fuentes += glob.glob(os.path.join(V, "caliente/*.c"))
CALIENTE = set(l.strip() for l in open(os.path.join(R, "docs/decomp/caliente.txt")) if l.strip())
if not SOLO:
    fuentes += [os.path.join(G, x) for x in ("faltan.c", "ctors.c", "tabla_fn.c")] + [asm]
fuentes = [f for f in fuentes if not re.search(r" \d+\.c$", f)]      # iCloud conflict copies ("fn_X 2.c")
hdrs = max(os.path.getmtime(h) for h in glob.glob(os.path.join(R, "src/decomp/*.h")) + glob.glob(os.path.join(R, "src/platform/*/*.h")))
incs = max([os.path.getmtime(i) for i in glob.glob(os.path.join(V, "*.inc"))] or [0])

def obj(f):
    rel = ("generated__" + os.path.basename(f)) if os.path.abspath(f).startswith(os.path.abspath(G)) else os.path.relpath(f, R).replace(os.sep, "__").replace("/", "__")
    return os.path.join(O, rel + ".o")
def pendientes():
    out = []
    for f in fuentes:
        o = obj(f)
        if "--limpiar" in sys.argv or os.path.basename(f) in ("faltan.c", "tabla_fn.c") or not os.path.exists(o) or \
           os.path.getmtime(o) < max(os.path.getmtime(f), hdrs if f.endswith(".c") else 0, incs if f.endswith("nv2a.c") else 0):
            out.append(f)
    return out

def compilar(f):
    extra = []
    if "/sin_modulo/" in f.replace(os.sep, "/"): extra += ["-DB3_NATIVA=1"]
    base = os.path.basename(f)
    if "/sin_modulo/" in f.replace(os.sep, "/") and base[3:11] in CALIENTE: extra += ["-Dfn_%s=fn_%s_nat" % (base[3:11], base[3:11])]
    if base in ("nv2a.c", "vgl_gles.c", "glhilo.c"): extra += GL_INC
    if base == "nv2a.c" and not os.environ.get("B3_SIN_GLHILO"): extra += ["-DB3_GLHILO_REC"]      # GL calls through the GL thread's queue (glhilo.c; B3_GLHILO=0 at run time: direct)
    if base == "nv2a.c" and os.environ.get("B3_PERF"): extra += ["-DB3_PERF"]
    if base in ("nv2a.c", "vgl_gles.c") and os.environ.get("B3_GLPERF"): extra += ["-DB3_GLPERF"]      # B3_GLPERF=1: time of each GL call type (GLPERF lines)      # B3_PERF=1: stage timers of the GPU thread (GPUVPT, PERFNV... in the log)
    if base in ("vgl_gles.c", "r36s_plat.c", "xdsound.c", "glhilo.c"): extra += SDL_CFLAGS
    if base == "xwma.c": extra += ["-I" + os.path.join(FFMPEG, "include")]
    if base in ("vkgl.c", "glhilo.c"): extra += GL_INC + ["-I" + VKH]
    if f.endswith(".cpp"):      # glslang wrapper: C++
        cmd = [CLANG.replace("clang", "clang++")] + TARGET + ["-O2", "-std=c++17", "-fPIC", "-I" + os.path.join(GLSLANG, "install/include"), "-I" + os.path.join(GLSLANG, "glslang-15.4.0"), "-c", f, "-o", obj(f)]
        r = subprocess.run(cmd, capture_output=True, text=True)
        return f, r.returncode, r.stderr
    flags = FLAGS
    if not os.environ.get("B3_SIN_HOT_O3") and base in ("nv2a.c", "nativo.c", "glhilo.c", "vgl_gles.c", "xkernel.c", "col_tri.c"):
        flags = [x if x != OPT else "-O3" for x in flags]      # (21-dic) #7: targeted -O3 on hot runtime files only
    if base in ("boot_main.c", "xkernel.c", "xespacio.c", "boot_prep.c", "xkernel_tabla.c", "nv2a.c", "vgl_gles.c", "r36s_plat.c", "glhilo.c") or f.endswith("faltan.c"):
        flags = [x for x in FLAGS if "instrument" not in x]       # as -finstrument-functions-exclude-file-list on the Vita
    if base in os.environ.get("B3_G_FILES", "").split(","): flags = [x if x != "-g0" else "-gline-tables-only" for x in flags]      # B3_G_FILES=a.c,b.c: line tables for profiling
    cmd = [CLANG] + TARGET + ["-c", f, "-o", obj(f)] if f.endswith(".S") else flags + extra + ["-c", f, "-o", obj(f)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    return f, r.returncode, r.stderr

pend = pendientes()
print("a compilar: %d de %d" % (len(pend), len(fuentes)), flush=True)
err = 0
with concurrent.futures.ThreadPoolExecutor(jobs) as ex:
    for i, (f, rc, e) in enumerate(ex.map(compilar, pend)):
        if rc:
            err += 1
            print("ERROR", os.path.relpath(f, R), "\n".join([l for l in e.splitlines() if "error:" in l][:12]) if e.strip() else "", flush=True)
        if (i + 1) % 500 == 0: print("  %d/%d" % (i + 1, len(pend)), flush=True)
if err: print("%d ficheros con errores" % err); sys.exit(1)
if SOLO: print("ok: todo compila (sin enlazar)"); sys.exit(0)
exe = os.path.join(B, "burnout3.armhf" if ARMHF else "burnout3.aarch64")
r = subprocess.run([CLANG] + TARGET + ["-fuse-ld=lld", "-no-pie", "-o", exe] + [obj(f) for f in fuentes] +
                   [os.path.join(FFMPEG, "lib", x) for x in ("libavformat.a", "libavcodec.a", "libavutil.a")] + ["-Wl,--start-group"] + [os.path.join(GLSLANG, "install/lib", x) for x in ("libglslang.a", "libMachineIndependent.a", "libGenericCodeGen.a", "libOSDependent.a", "libSPIRV.a", "libglslang-default-resource-limits.a")] + ["-Wl,--end-group", "-lstdc++"] + ["-L" + LIBDIR, "-l:libSDL2-2.0.so.0", "-lGLESv2", "-lm", "-lpthread", "-ldl", "-Wl,--export-dynamic", "-Wl,--gc-sections", "-Wl,--error-limit=0"] +
                   (["-Wl,--unresolved-symbols=ignore-all"] if os.environ.get("B3_SIN_RESOLVER") else []), capture_output=True, text=True)
if r.returncode:
    und = sorted(set(re.findall(r"undefined symbol: (\S+)", r.stderr)))
    print("\n".join(und) if und else r.stderr[-4000:]); print("%d símbolos sin definir" % len(und)); sys.exit(1)
print("ok: " + exe)
