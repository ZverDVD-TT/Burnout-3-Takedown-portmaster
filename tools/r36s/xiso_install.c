/* xiso_install.c - first-run installer of the PortMaster package: copies the game's files out of the player's own Xbox disc image (XDVDFS).
 *   xiso_install --check IMAGE         exit 0: a PAL Burnout 3: Takedown image; prints why not otherwise
 *   xiso_install IMAGE DIR             installs into DIR (progress on stdout)
 * Interrupted installs continue: each file is written as X.part, flushed and renamed, and default.xbe (which the launcher looks for) comes last.
 * The image is only read. */
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>
#define SEC 2048ull
#define BUF (4u << 20)
#define TITLE 0x4541005Bu      /* Burnout 3: Takedown, Europe */
#define XBE_SIZE 4308992u      /* the build the port's code comes from */
typedef struct { char *name; uint64_t off; uint32_t size; } file_t;
static file_t *files; static int nfiles, cap, nodes;
static int img = -1; static uint64_t base, img_size;
static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static void fail(const char *msg) { printf("PATCH_FAIL_MSG:%s\n%s\n", msg, msg); exit(1); }
static void rd(void *b, size_t n, uint64_t off)
{
    uint8_t *p = b;
    while (n) { ssize_t r = pread(img, p, n, (off_t)off); if (r < 0 && errno == EINTR) continue; if (r <= 0) fail("The disc image is damaged or incomplete. Copy it to the card again."); p += r; n -= (size_t)r; off += (uint64_t)r; }
}
static void dir(uint32_t sector, uint32_t size, const char *pre, int depth);
static void node(const uint8_t *t, uint32_t size, uint32_t o, const char *pre, int depth)
{
    while (1) {
        if (o + 14 > size || (t[o] == 0xFF && t[o + 1] == 0xFF)) return;
        if (++nodes > 20000) fail("The disc image is damaged: its file list has a loop.");
        uint32_t l = t[o] | t[o + 1] << 8, r = t[o + 2] | t[o + 3] << 8, s = le32(t + o + 4), n = le32(t + o + 8), nl = t[o + 13];
        if (o + 14 + nl > size || !nl) fail("The disc image is damaged: bad file list.");
        char nm[600]; snprintf(nm, sizeof nm, "%s%.*s", pre, (int)nl, (const char *)t + o + 14);
        if (strlen(nm) != strlen(pre) + nl || memchr(t + o + 14, '/', nl) || memchr(t + o + 14, '\\', nl) || t[o + 14] == '.') fail("The disc image is damaged: bad file name.");
        if (l) node(t, size, l * 4, pre, depth);
        if (t[o + 12] & 0x10) { strcat(nm, "/"); if (n) dir(s, n, nm, depth + 1); }
        else {
            if (base + s * SEC + n > img_size) fail("The disc image is incomplete. Copy it to the card again.");
            if (nfiles == cap) { cap = cap ? cap * 2 : 1024; files = realloc(files, (size_t)cap * sizeof *files); if (!files) fail("Not enough memory."); }
            files[nfiles++] = (file_t){ strdup(nm), base + s * SEC, n };
        }
        if (!r) return;
        o = r * 4;
    }
}
static void dir(uint32_t sector, uint32_t size, const char *pre, int depth)
{
    if (depth > 8 || size > (1u << 20) || strlen(pre) > 300) fail("The disc image is damaged: bad folder.");
    uint8_t *t = malloc(size); if (!t) fail("Not enough memory.");
    rd(t, size, base + sector * SEC); node(t, size, 0, pre, depth); free(t);
}
static file_t *find(const char *n) { for (int i = 0; i < nfiles; i++) if (!strcasecmp(files[i].name, n)) return &files[i]; return NULL; }
static void open_image(const char *path)
{
    static const uint64_t at[] = { 0, 0xFD90000, 0x18300000, 0x2080000 };      /* a plain xiso, then full-disc dumps */
    uint8_t h[28]; struct stat st; int i, ok = 0;
    img = open(path, O_RDONLY); if (img < 0 || fstat(img, &st)) fail("The disc image can't be opened.");
    img_size = (uint64_t)st.st_size;
    for (i = 0; i < 4 && !ok; i++) if (at[i] + 33 * SEC <= img_size) { rd(h, 28, at[i] + 32 * SEC); if (!memcmp(h, "MICROSOFT*XBOX*MEDIA", 20)) { base = at[i]; ok = 1; } }
    if (!ok) fail("This is not an Xbox disc image.");
    dir(le32(h + 20), le32(h + 24), "", 0);
    file_t *x = find("default.xbe"); uint8_t hd[0x180], c[0xB0];
    if (!x || x->size < 0x1000) fail("This disc image has no Xbox game (default.xbe).");
    rd(hd, sizeof hd, x->off);
    uint32_t ca = le32(hd + 0x118) - le32(hd + 0x104);
    if (memcmp(hd, "XBEH", 4) || ca > x->size - sizeof c) fail("This disc image has a damaged default.xbe.");
    rd(c, sizeof c, x->off + ca);
    if (le32(c + 8) != TITLE) fail("This is not the PAL Xbox disc of Burnout 3: Takedown.");
    if (!(le32(c + 0xA0) & 4) || x->size != XBE_SIZE) fail("This is another edition of Burnout 3. The port needs the European one (En, Es, Nl, Sv).");
}
static int by_off(const void *a, const void *b) { const file_t *x = a, *y = b; int d = !strcasecmp(x->name, "default.xbe") - !strcasecmp(y->name, "default.xbe"); return d ? d : (x->off > y->off) - (x->off < y->off); }
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }
int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc == 3 && !strcmp(argv[1], "--check")) { open_image(argv[2]); return 0; }
    if (argc != 3) { fprintf(stderr, "usage: %s [--check] IMAGE [DIR]\n", argv[0]); return 2; }
    open_image(argv[1]);
    if (mkdir(argv[2], 0755) && errno != EEXIST) fail("The gamedata folder can't be made.");
    if (chdir(argv[2])) fail("The gamedata folder can't be opened.");
    /* the console's own update programs aren't part of the game */
    int k = 0; for (int i = 0; i < nfiles; i++) if (strcasecmp(files[i].name, "update.xbe") && strcasecmp(files[i].name, "dashupdate.xbe")) files[k++] = files[i];
    nfiles = k; qsort(files, (size_t)nfiles, sizeof *files, by_off);
    struct statvfs v; struct stat st; uint64_t left = 0, need = 0, done = 0; int skipped = 0;
    if (statvfs(".", &v)) fail("The card's free space can't be read.");
    uint64_t cl = v.f_frsize ? v.f_frsize : 4096;
    for (int i = 0; i < nfiles; i++) {
        if (!stat(files[i].name, &st) && S_ISREG(st.st_mode) && (uint64_t)st.st_size == files[i].size && strcasecmp(files[i].name, "default.xbe")) { files[i].off = UINT64_MAX; skipped++; continue; }
        left += files[i].size; need += (files[i].size + cl - 1) / cl * cl;
    }
    need += 32ull << 20;
    uint64_t avail = (uint64_t)v.f_bavail * cl;
    if (avail < need) { char m[200]; snprintf(m, sizeof m, "Not enough space on the card: %llu MB needed, %llu MB free.", (unsigned long long)(need >> 20), (unsigned long long)(avail >> 20)); fail(m); }
    if (skipped) printf("Continuing: %d files are already installed.\n", skipped);
    printf("Installing %d files, %llu MB...\n", nfiles - skipped, (unsigned long long)(left >> 20));
    uint8_t *b; if (posix_memalign((void **)&b, 4096, BUF)) fail("Not enough memory.");
    posix_fadvise(img, 0, 0, POSIX_FADV_SEQUENTIAL);
    double t0 = now(); int shown = 0;
    for (int i = 0; i < nfiles; i++) {
        file_t *f = &files[i]; if (f->off == UINT64_MAX) continue;
        for (char *s = strchr(f->name, '/'); s; s = strchr(s + 1, '/')) { *s = 0; if (mkdir(f->name, 0755) && errno != EEXIST) fail("A game folder can't be made on the card."); *s = '/'; }
        char part[700]; snprintf(part, sizeof part, "%s.part", f->name);
        int o = open(part, O_WRONLY | O_CREAT | O_TRUNC, 0644); if (o < 0) fail("A game file can't be made on the card.");
        for (uint32_t p = 0; p < f->size;) {
            uint32_t n = f->size - p < BUF ? f->size - p : BUF; rd(b, n, f->off + p);
            for (uint32_t w = 0; w < n;) { ssize_t r = write(o, b + w, n - w); if (r < 0 && errno == EINTR) continue; if (r <= 0) { unlink(part); fail(errno == ENOSPC ? "The card is full." : "Writing to the card failed."); } w += (uint32_t)r; }
            p += n; done += n;
            int pc = (int)(done * 100 / (left ? left : 1)) / 5 * 5;
            if (pc > shown && pc < 100) { double e = now() - t0; shown = pc; int s = (int)(e * (double)(left - done) / (double)done + 0.5); printf("%3d%%  about %d min %02d s left\n", pc, s / 60, s % 60); }
        }
        if (fsync(o) || close(o)) fail("Writing to the card failed.");
        if (!strcasecmp(f->name, "default.xbe")) sync();      /* everything else is on the card before the file that marks the install as done */
        if (rename(part, f->name)) fail("A game file can't be renamed on the card.");
        posix_fadvise(img, (off_t)f->off, f->size, POSIX_FADV_DONTNEED);
    }
    sync();
    double e = now() - t0;
    printf("100%%  %d files in %d min %02d s (%.1f MB/s)\n", nfiles - skipped, (int)e / 60, (int)e % 60, (double)left / 1e6 / (e > 0.01 ? e : 0.01));
    return 0;
}
