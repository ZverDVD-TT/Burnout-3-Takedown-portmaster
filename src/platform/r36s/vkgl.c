/* vkgl.c — R36S: the GLES 2 subset the renderer uses, implemented on Vulkan (MaliSX2, loaded from the port's vulkan/ folder).
 * Selected with B3_VULKAN=1: the GL thread (glhilo.c) then replays the recorded commands into these functions instead of GLES.
 * Same picture as the GLES path: images keep GL's memory layout (row 0 = GL's bottom row, plain viewport), the winding is
 * mirrored (GL CCW = Vulkan CW), vertex shaders map GL's depth range [-1,1] to [0,1], and the screen is the 4:3 crop of the
 * default framebuffer, flipped and scaled onto the panel through VK_KHR_display.
 * Built on: dynamic rendering, push descriptors, extended dynamic state (cull, front face, depth test/write/compare, topology),
 * one pipeline per (program, vertex layout, blend, target formats), a per-frame ring for vertices, indices and uniforms in the
 * GPU's host-visible memory (Mali: unified memory), all images in GENERAL layout with full barriers between passes. */
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include "vk_glsl.h"
extern void boot_log(const char *, ...);

#ifndef GL_CG_VERTEX_SHADER_EXT
#define GL_CG_VERTEX_SHADER_EXT 0x9A01      /* vitaGL.h */
#define GL_CG_FRAGMENT_SHADER_EXT 0x9A02
#endif
#ifndef GL_MIN
#define GL_MIN 0x8007
#define GL_MAX 0x8008
#endif
#ifndef GL_DEPTH_STENCIL_ATTACHMENT
#define GL_DEPTH_STENCIL_ATTACHMENT 0x821A
#endif
#define GL_PROJECTION_ 0x1701
#define GL_VERTEX_ARRAY_ 0x8074
#define GL_COLOR_ARRAY_ 0x8076
#define GL_TEXTURE_COORD_ARRAY_ 0x8078
#define GL_TEXTURE_2D_ 0x0DE1

/* ---------------------------------------------------------------- Vulkan entry points */
#define VKF_INST(X) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties) X(vkGetPhysicalDeviceMemoryProperties) \
    X(vkGetPhysicalDeviceQueueFamilyProperties) X(vkCreateDevice) X(vkGetDeviceProcAddr) X(vkGetPhysicalDeviceDisplayPropertiesKHR) \
    X(vkGetDisplayModePropertiesKHR) X(vkGetPhysicalDeviceDisplayPlanePropertiesKHR) X(vkGetDisplayPlaneSupportedDisplaysKHR) \
    X(vkCreateDisplayPlaneSurfaceKHR) X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) X(vkGetPhysicalDeviceSurfaceFormatsKHR) \
    X(vkGetPhysicalDeviceSurfaceSupportKHR) X(vkGetPhysicalDeviceFormatProperties)
#define VKF_DEV(X) X(vkGetDeviceQueue) X(vkCreateCommandPool) X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) \
    X(vkQueueSubmit) X(vkQueueWaitIdle) X(vkCreateFence) X(vkWaitForFences) X(vkResetFences) X(vkCreateSemaphore) X(vkCreateBuffer) \
    X(vkGetBufferMemoryRequirements) X(vkAllocateMemory) X(vkBindBufferMemory) X(vkMapMemory) X(vkCreateImage) X(vkGetImageMemoryRequirements) \
    X(vkBindImageMemory) X(vkCreateImageView) X(vkDestroyImage) X(vkDestroyImageView) X(vkFreeMemory) X(vkDestroyBuffer) X(vkCreateSampler) \
    X(vkCreateShaderModule) X(vkCreateDescriptorSetLayout) X(vkCreatePipelineLayout) X(vkCreateGraphicsPipelines) X(vkCreatePipelineCache) \
    X(vkGetPipelineCacheData) X(vkCmdBeginRendering) X(vkCmdEndRendering) X(vkCmdBindPipeline) X(vkCmdSetViewport) X(vkCmdSetScissor) \
    X(vkCmdSetCullMode) X(vkCmdSetFrontFace) X(vkCmdSetDepthTestEnable) X(vkCmdSetDepthWriteEnable) X(vkCmdSetDepthCompareOp) \
    X(vkCmdSetPrimitiveTopology) X(vkCmdPushDescriptorSetKHR) X(vkCmdBindVertexBuffers) X(vkCmdBindIndexBuffer) X(vkCmdDraw) \
    X(vkCmdDrawIndexed) X(vkCmdPipelineBarrier) X(vkCmdCopyBufferToImage) X(vkCmdCopyImageToBuffer) X(vkCmdBlitImage) \
    X(vkCmdClearAttachments) X(vkCmdClearColorImage) X(vkCreateSwapchainKHR) X(vkGetSwapchainImagesKHR) X(vkAcquireNextImageKHR) \
    X(vkQueuePresentKHR) X(vkResetCommandBuffer) X(vkDeviceWaitIdle) X(vkDestroyPipeline) X(vkCmdSetStencilTestEnable) X(vkCmdSetDepthBoundsTestEnable)
#define VK_DECL(f) static PFN_##f f;
VKF_INST(VK_DECL) VKF_DEV(VK_DECL)
static PFN_vkGetInstanceProcAddr gipa; static PFN_vkCreateInstance p_vkCreateInstance;

/* ---------------------------------------------------------------- device and frame */
#define NSLOT 2
#define RING_TAM (24u << 20)
typedef struct { VkBuffer b; VkDeviceMemory m; uint8_t *p; uint32_t tam, pos; } vk_ring;
typedef struct { VkImage img; VkDeviceMemory mem; VkImageView vista; VkBuffer buf; } vk_basura;
static VkInstance inst; static VkPhysicalDevice pd; static VkDevice dev; static VkQueue cola; static uint32_t qfam;
static VkCommandPool pool; static VkCommandBuffer cb[NSLOT]; static VkFence valla[NSLOT]; static VkSemaphore sem_img[NSLOT], sem_fin[NSLOT];
static vk_ring ring[NSLOT]; static int slot; static unsigned vk_fr = 1;      /* frame number, for "uploaded this frame" checks */
static vk_basura *basura[NSLOT]; static int nbasura[NSLOT], capbasura[NSLOT];
static VkPhysicalDeviceMemoryProperties memp; static uint32_t mem_hv = 0;      /* host-visible memory type */
static VkSurfaceKHR sup; static VkSwapchainKHR sc; static VkImage sc_img[4]; static uint32_t sc_n, sc_w = 640, sc_h = 480; static VkFormat sc_fmt;
static VkPipelineCache pcache; static int vk_ok;
static int fw = 960, fh = 544;      /* default framebuffer (the size the game asked for) */
static VkFormat vk_fmt_prof = VK_FORMAT_D32_SFLOAT;      /* (11-dic) 24-bit depth targets as D32F (MaliSX2 compresses D32F depth on v7); B3_VK_D24=1: X8_D24 */
static unsigned dg_pases, dg_cortes_subida; static double dg_espera_ms, dg_swap_ms, dg_adq_ms, dg_pres_ms, dg_dib_ms;
static double ahora_ms(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6; }
static unsigned dg_dib, dg_noprog, dg_nopase, dg_nopipe, dg_vacio, dg_link_ok, dg_link_mal, dg_tex;      /* DIAG counters (VKGL/5s) */

static uint32_t mem_tipo(uint32_t bits, VkMemoryPropertyFlags want)
{
    uint32_t i; for (i = 0; i < memp.memoryTypeCount; i++) if ((bits >> i & 1u) && (memp.memoryTypes[i].propertyFlags & want) == want) return i;
    for (i = 0; i < memp.memoryTypeCount; i++) if (bits >> i & 1u) return i;
    return 0;
}
static VkDeviceMemory alojar(VkMemoryRequirements r, VkMemoryPropertyFlags want)
{
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, r.size, mem_tipo(r.memoryTypeBits, want) }; VkDeviceMemory m = VK_NULL_HANDLE;
    if (vkAllocateMemory(dev, &ai, NULL, &m) != VK_SUCCESS) boot_log("VKGL: sin memoria (%llu bytes)", (unsigned long long)r.size);
    return m;
}
static int crear_buffer(VkDeviceSize n, VkBufferUsageFlags uso, VkBuffer *b, VkDeviceMemory *m, uint8_t **p)
{
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, n, uso, VK_SHARING_MODE_EXCLUSIVE, 0, NULL }; VkMemoryRequirements r;
    if (vkCreateBuffer(dev, &bi, NULL, b) != VK_SUCCESS) return 0;
    vkGetBufferMemoryRequirements(dev, *b, &r); *m = alojar(r, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (!*m) return 0;
    vkBindBufferMemory(dev, *b, *m, 0);
    if (p) vkMapMemory(dev, *m, 0, VK_WHOLE_SIZE, 0, (void **)p);
    return 1;
}
static void tirar(VkImage img, VkDeviceMemory mem, VkImageView v, VkBuffer b)
{   /* freed when this slot's frame is known to be finished */
    vk_basura *g; if (nbasura[slot] == capbasura[slot]) { capbasura[slot] = capbasura[slot] ? capbasura[slot] * 2 : 64; basura[slot] = (vk_basura *)realloc(basura[slot], (size_t)capbasura[slot] * sizeof *g); }
    g = &basura[slot][nbasura[slot]++]; g->img = img; g->mem = mem; g->vista = v; g->buf = b;
}
static void vaciar_basura(int s)
{
    int i; for (i = 0; i < nbasura[s]; i++) { vk_basura *g = &basura[s][i];
        if (g->vista) vkDestroyImageView(dev, g->vista, NULL); if (g->img) vkDestroyImage(dev, g->img, NULL); if (g->buf) vkDestroyBuffer(dev, g->buf, NULL); if (g->mem) vkFreeMemory(dev, g->mem, NULL); }
    nbasura[s] = 0;
}
/* ring memory of the current frame */
static uint32_t ring_alloc(uint32_t n, uint32_t al)
{
    vk_ring *r = &ring[slot]; uint32_t o = (r->pos + al - 1u) & ~(al - 1u);
    if (o + n > r->tam) { static unsigned av; if (av++ < 5) boot_log("VKGL: anillo del fotograma lleno (%u MB): se reutiliza desde el principio", r->tam >> 20); o = 0; }
    r->pos = o + n; return o;
}

/* ---------------------------------------------------------------- GL objects */
typedef struct { int usado; VkImage img; VkDeviceMemory mem; VkImageView vista; VkFormat fmt; int w, h, prof; GLenum min, mag, ws, wt; int alias_def; } vt_tex;      /* alias_def: a 1:1 copy of the screen image: sampled from it directly */
typedef struct { int usado; VkBuffer b; VkDeviceMemory m; uint8_t *p; uint32_t tam; } vt_buf;
typedef struct { int usado; GLuint col_tex, prof_rb, prof_tex; } vt_fbo;
typedef struct { int usado; VkImage img; VkDeviceMemory mem; VkImageView vista; VkFormat fmt; int w, h; } vt_rb;
typedef struct { int usado; int vert, cg; char *src; int na; char at[16][16]; } vt_sh;
typedef struct { int usado, ok, gen; GLuint sh[4]; int nsh; struct { GLuint i; char nom[24]; } ba[16]; int nba;
    VkShaderModule mv, mf; VkDescriptorSetLayout dsl; VkPipelineLayout pl; vkg_uni uni[VKG_MAX_UNI]; int nuni, ubo_tam; uint8_t *ubo; int sucio;
    uint32_t ubo_off; unsigned ubo_fr; int unidad[VKG_MAX_UNI]; int nent; struct { int loc, comp; } ent[16]; char log[512]; } vt_prog;
#define MAXTEX 8192
#define MAXBUF 8192
#define MAXFBO 512
#define MAXRB 512
#define MAXSH 4096
#define MAXPROG 2048
static vt_tex tex[MAXTEX]; static vt_buf buf[MAXBUF]; static vt_fbo fbo[MAXFBO]; static vt_rb rb[MAXRB]; static vt_sh shd[MAXSH]; static vt_prog prog[MAXPROG];
static VkImage def_img, def_prof_img; static VkDeviceMemory def_mem, def_prof_mem; static VkImageView def_vista, def_prof_vista;

/* GL state */
typedef struct { int en; GLint size; GLenum type; int norm; GLsizei stride; GLuint b; uintptr_t off; const uint8_t *cli; } vt_atr;
static struct {
    GLuint prog, abuf, ebuf, fb, rb; int unidad; GLuint tu[16];
    vt_atr at[16]; float cte[16][4];
    int blend, dtest, cull, scis; GLenum bs, bd, be, df, cf, ff; int dmask;
    int vp[4], sc[4]; float cc[4];
    /* fixed function (vitaGL emulation) */
    int mm, pn[2], tex2d; float pila[2][8][16]; struct { int en; GLint size; GLenum type; GLsizei stride; const uint8_t *p; } ffa[3];
} E;

/* ---------------------------------------------------------------- command recording */
static int grabando, en_pase; static GLuint pase_fb;      /* rendering open on framebuffer pase_fb */
static int pend;      /* (11-dic) target chosen (pase_fb), rendering not begun yet: clears before the first draw become load ops */
static int pend_ccol, pend_cprof; static float pend_cc[4];
static VkImageView pend_cv, pend_dv;
static void comenzar(void);
static VkPipeline pipe_act; static VkPipelineLayout pl_act;
static struct { int ok; int cull, ff, dt, dw, op, top; VkViewport vp; VkRect2D sc; } din;      /* dynamic state already set in this pass */

static void barrera_total(void)
{   /* (11-dic) only the fragment and transfer stages: an ALL_COMMANDS barrier made the next pass's vertex/tiler job wait for the
     * previous fragment job on Mali (the GPU took ~30 ms a frame). Attachments written -> sampled, copied or attached again. */
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT };
    const VkPipelineStageFlags fr = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
    vkCmdPipelineBarrier(cb[slot], fr, fr, 0, 1, &mb, 0, NULL, 0, NULL);
}
static void empezar_cb(void)
{
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, NULL };
    if (grabando) return;
    vkResetCommandBuffer(cb[slot], 0); vkBeginCommandBuffer(cb[slot], &bi); grabando = 1; pipe_act = VK_NULL_HANDLE; pl_act = VK_NULL_HANDLE;
}
/* (11-dic) a depth-only clear with nothing drawn yet (an empty pass just for it, ~0.5 ms of GPU) waits for the next pass on that depth
 * image, where it becomes its load op (depth is never sampled). B3_VK_PROF_DIRECTA=1: an empty pass as before */
static VkImageView prof_pend[8]; static int nprof_pend;
static void cerrar_pase(void)
{
    if (pend && pend_cprof && !pend_ccol && pend_dv && !getenv("B3_VK_PROF_DIRECTA")) { int k_; for (k_ = 0; k_ < nprof_pend && prof_pend[k_] != pend_dv; k_++) {} if (k_ == nprof_pend && nprof_pend < 8) prof_pend[nprof_pend++] = pend_dv; pend = 0; return; }
    if (pend) { if (pend_ccol || pend_cprof) comenzar(); else { pend = 0; return; } }      /* only clears: done as load ops in an empty pass */
    if (!en_pase) return;
    vkCmdEndRendering(cb[slot]); en_pase = 0; barrera_total();
}
/* submit what is recorded and wait for it (read-backs, glFinish); recording continues in the same frame slot */
static void enviar_y_esperar(void)
{
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 0, NULL, NULL, 1, &cb[slot], 0, NULL };
    cerrar_pase(); if (!grabando) return;
    vkEndCommandBuffer(cb[slot]); grabando = 0;
    vkResetFences(dev, 1, &valla[slot]); vkQueueSubmit(cola, 1, &si, valla[slot]); vkWaitForFences(dev, 1, &valla[slot], VK_TRUE, UINT64_MAX);
    empezar_cb();
}

/* ---------------------------------------------------------------- images */
static void transicion_general(VkImage img, VkImageAspectFlags asp)
{
    VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, 0, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
        VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, img, { asp, 0, 1, 0, 1 } };
    empezar_cb(); cerrar_pase();
    vkCmdPipelineBarrier(cb[slot], VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}
static int crear_imagen(int w, int h, VkFormat f, int prof, VkImage *img, VkDeviceMemory *mem, VkImageView *vista)
{
    VkImageCreateInfo ii = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, 0, VK_IMAGE_TYPE_2D, f, { (uint32_t)w, (uint32_t)h, 1 }, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL,
        prof ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT      /* (11-dic) depth only: never sampled or copied, so the driver may compress it (AFBC) */
             : (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT),
        VK_SHARING_MODE_EXCLUSIVE, 0, NULL, VK_IMAGE_LAYOUT_UNDEFINED };
    VkMemoryRequirements r; VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, VK_NULL_HANDLE, VK_IMAGE_VIEW_TYPE_2D, f,
        { VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY },
        { prof ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    if (w < 1) w = 1; if (h < 1) h = 1; ii.extent.width = (uint32_t)w; ii.extent.height = (uint32_t)h;
    if (vkCreateImage(dev, &ii, NULL, img) != VK_SUCCESS) { boot_log("VKGL: no se pudo crear una imagen %dx%d formato %d", w, h, (int)f); return 0; }
    vkGetImageMemoryRequirements(dev, *img, &r); *mem = alojar(r, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    vkBindImageMemory(dev, *img, *mem, 0);
    vi.image = *img; vkCreateImageView(dev, &vi, NULL, vista);
    if (prof) {      /* depth lives in DEPTH_STENCIL_ATTACHMENT_OPTIMAL for good */
        VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, 0, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, *img, { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 } };
        empezar_cb(); cerrar_pase();
        vkCmdPipelineBarrier(cb[slot], VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    } else transicion_general(*img, VK_IMAGE_ASPECT_COLOR_BIT);
    return 1;
}

/* ---------------------------------------------------------------- samplers */
typedef struct { GLenum min, mag, ws, wt; VkSampler s; } vt_samp; static vt_samp samp[64]; static int nsamp;
static VkSamplerAddressMode modo_borde(GLenum w) { return w == GL_REPEAT ? VK_SAMPLER_ADDRESS_MODE_REPEAT : w == GL_MIRRORED_REPEAT ? VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; }
static VkSampler muestreador(const vt_tex *t)
{
    int i; VkSamplerCreateInfo si; VkSampler s;
    for (i = 0; i < nsamp; i++) if (samp[i].min == t->min && samp[i].mag == t->mag && samp[i].ws == t->ws && samp[i].wt == t->wt) return samp[i].s;
    memset(&si, 0, sizeof si); si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    si.magFilter = t->mag == GL_NEAREST ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
    si.minFilter = (t->min == GL_NEAREST || t->min == GL_NEAREST_MIPMAP_NEAREST || t->min == GL_NEAREST_MIPMAP_LINEAR) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST; si.addressModeU = modo_borde(t->ws); si.addressModeV = modo_borde(t->wt); si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.maxLod = 0.f; si.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    vkCreateSampler(dev, &si, NULL, &s);
    if (nsamp < 64) { samp[nsamp].min = t->min; samp[nsamp].mag = t->mag; samp[nsamp].ws = t->ws; samp[nsamp].wt = t->wt; samp[nsamp].s = s; nsamp++; }
    return s;
}

/* ---------------------------------------------------------------- names */
static GLuint libre(void *base, size_t tam, int max)
{
    int i; for (i = 1; i < max; i++) { int *u = (int *)((uint8_t *)base + (size_t)i * tam); if (!*u) { *u = 1; return (GLuint)i; } }
    return 0;
}
void vk_glGenTextures(GLsizei n, GLuint *r) { int i; for (i = 0; i < n; i++) { r[i] = libre(tex, sizeof tex[0], MAXTEX); tex[r[i]].min = GL_NEAREST_MIPMAP_LINEAR; tex[r[i]].mag = GL_LINEAR; tex[r[i]].ws = tex[r[i]].wt = GL_REPEAT; } }
void vk_glGenBuffers(GLsizei n, GLuint *r) { int i; for (i = 0; i < n; i++) r[i] = libre(buf, sizeof buf[0], MAXBUF); }
void vk_glGenFramebuffers(GLsizei n, GLuint *r) { int i; for (i = 0; i < n; i++) r[i] = libre(fbo, sizeof fbo[0], MAXFBO); }
void vk_glGenRenderbuffers(GLsizei n, GLuint *r) { int i; for (i = 0; i < n; i++) r[i] = libre(rb, sizeof rb[0], MAXRB); }
GLuint vk_glCreateShader(GLenum t) { GLuint id = libre(shd, sizeof shd[0], MAXSH); if (id) { shd[id].vert = t == GL_VERTEX_SHADER || t == GL_CG_VERTEX_SHADER_EXT; shd[id].cg = t == GL_CG_VERTEX_SHADER_EXT || t == GL_CG_FRAGMENT_SHADER_EXT; shd[id].src = NULL; shd[id].na = 0; } return id; }
GLuint vk_glCreateProgram(void) { GLuint id = libre(prog, sizeof prog[0], MAXPROG); if (id) { vt_prog *p = &prog[id]; int g = p->gen; memset(p, 0, sizeof *p); p->usado = 1; p->gen = g + 1; } return id; }
void vk_glDeleteShader(GLuint s) { if (s && s < MAXSH && shd[s].usado) { free(shd[s].src); memset(&shd[s], 0, sizeof shd[s]); } }
void vk_glDeleteTextures(GLsizei n, const GLuint *ids)
{
    int i; for (i = 0; i < n; i++) { GLuint t = ids[i]; if (!t || t >= MAXTEX || !tex[t].usado) continue;
        if (tex[t].img) tirar(tex[t].img, tex[t].mem, tex[t].vista, VK_NULL_HANDLE);
        memset(&tex[t], 0, sizeof tex[t]); { int u; for (u = 0; u < 16; u++) if (E.tu[u] == t) E.tu[u] = 0; } }
}
void vk_glDeleteBuffers(GLsizei n, const GLuint *ids)
{
    int i; for (i = 0; i < n; i++) { GLuint b = ids[i]; if (!b || b >= MAXBUF || !buf[b].usado) continue;
        if (buf[b].b) tirar(VK_NULL_HANDLE, buf[b].m, VK_NULL_HANDLE, buf[b].b);
        memset(&buf[b], 0, sizeof buf[b]); if (E.abuf == b) E.abuf = 0; if (E.ebuf == b) E.ebuf = 0; }
}

/* ---------------------------------------------------------------- textures */
void vk_glActiveTexture(GLenum u) { E.unidad = (int)(u - GL_TEXTURE0) & 15; }
void vk_glBindTexture(GLenum t, GLuint id) { (void)t; E.tu[E.unidad] = id < MAXTEX ? id : 0; }
void vk_glTexParameteri(GLenum t, GLenum p, GLint v)
{
    vt_tex *x = &tex[E.tu[E.unidad]]; (void)t; if (!E.tu[E.unidad]) return;
    if (p == GL_TEXTURE_MIN_FILTER) x->min = (GLenum)v; else if (p == GL_TEXTURE_MAG_FILTER) x->mag = (GLenum)v;
    else if (p == GL_TEXTURE_WRAP_S) x->ws = (GLenum)v; else if (p == GL_TEXTURE_WRAP_T) x->wt = (GLenum)v;
}
void vk_glPixelStorei(GLenum p, GLint v) { (void)p; (void)v; }
void vk_glTexImage2D(GLenum t, GLint lv, GLint ifmt, GLsizei w, GLsizei h, GLint b, GLenum fmt, GLenum tipo, const void *pix)
{
    GLuint id = E.tu[E.unidad]; vt_tex *x; VkFormat f = fmt == GL_BGRA_EXT ? VK_FORMAT_B8G8R8A8_UNORM : VK_FORMAT_R8G8B8A8_UNORM; (void)t; (void)ifmt; (void)b;
    if (!id || lv != 0) { static unsigned av; if (lv && av++ < 3) boot_log("VKGL: nivel de mip %d ignorado", lv); return; }
    if (tipo != GL_UNSIGNED_BYTE || (fmt != GL_RGBA && fmt != GL_BGRA_EXT)) { static unsigned av; if (av++ < 5) boot_log("VKGL: glTexImage2D formato %X tipo %X sin soporte", fmt, tipo); return; }
    x = &tex[id]; empezar_cb();
    if (!x->img || x->w != w || x->h != h || x->fmt != f) {
        if (x->img) tirar(x->img, x->mem, x->vista, VK_NULL_HANDLE);
        x->img = VK_NULL_HANDLE; x->w = w; x->h = h; x->fmt = f; x->prof = 0;
        if (!crear_imagen(w, h, f, 0, &x->img, &x->mem, &x->vista)) { x->img = VK_NULL_HANDLE; return; }
    }
    dg_tex++;
    if (pix) {      /* staging in the frame ring, then a copy outside any pass */
        uint32_t n = (uint32_t)w * (uint32_t)h * 4u, o = ring_alloc(n, 16);
        VkBufferImageCopy c = { o, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { (uint32_t)w, (uint32_t)h, 1 } };
        memcpy(ring[slot].p + o, pix, n);
        if (en_pase) dg_cortes_subida++;
        cerrar_pase();
        vkCmdCopyBufferToImage(cb[slot], ring[slot].b, x->img, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
        barrera_total();
    }
}

/* ---------------------------------------------------------------- buffers */
void vk_glBindBuffer(GLenum t, GLuint id) { if (t == GL_ARRAY_BUFFER) E.abuf = id; else E.ebuf = id; }
void vk_glBufferData(GLenum t, GLsizeiptr n, const void *d, GLenum uso)
{
    GLuint id = t == GL_ARRAY_BUFFER ? E.abuf : E.ebuf; vt_buf *x; (void)uso;
    if (!id || id >= MAXBUF) return;
    x = &buf[id];
    if (!x->b || x->tam < (uint32_t)n) {      /* a new buffer: the old one may still be read by frames in flight */
        if (x->b) tirar(VK_NULL_HANDLE, x->m, VK_NULL_HANDLE, x->b);
        x->tam = (uint32_t)n < 256u ? 256u : (uint32_t)n;
        if (!crear_buffer(x->tam, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT, &x->b, &x->m, &x->p)) { x->b = VK_NULL_HANDLE; return; }
    } else if (d) {      /* rewritten in place: give it fresh storage so frames in flight keep the old contents */
        tirar(VK_NULL_HANDLE, x->m, VK_NULL_HANDLE, x->b);
        if (!crear_buffer(x->tam, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT, &x->b, &x->m, &x->p)) { x->b = VK_NULL_HANDLE; return; }
    }
    if (d) memcpy(x->p, d, (size_t)n);
}

/* ---------------------------------------------------------------- framebuffers */
void vk_glBindFramebuffer(GLenum t, GLuint id) { (void)t; E.fb = id < MAXFBO ? id : 0; }
void vk_glBindRenderbuffer(GLenum t, GLuint id) { (void)t; E.rb = id < MAXRB ? id : 0; }
void vk_glRenderbufferStorage(GLenum t, GLenum f, GLsizei w, GLsizei h)
{
    vt_rb *r = &rb[E.rb]; VkFormat vf = (f == GL_DEPTH_COMPONENT16) ? VK_FORMAT_D16_UNORM : vk_fmt_prof; (void)t;
    if (!E.rb) return;
    if (r->img && r->w == w && r->h == h && r->fmt == vf) return;
    if (r->img) tirar(r->img, r->mem, r->vista, VK_NULL_HANDLE);
    r->w = w; r->h = h; r->fmt = vf; if (!crear_imagen(w, h, vf, 1, &r->img, &r->mem, &r->vista)) r->img = VK_NULL_HANDLE;
}
void vk_glFramebufferTexture2D(GLenum t, GLenum att, GLenum tt, GLuint id, GLint lv)
{
    vt_fbo *f = &fbo[E.fb]; (void)t; (void)tt; (void)lv; if (!E.fb) return;
    if (att == GL_COLOR_ATTACHMENT0) f->col_tex = id; else if (att == GL_DEPTH_ATTACHMENT) f->prof_tex = id;
    if (E.fb == pase_fb && (en_pase || pend)) cerrar_pase();
}
void vk_glFramebufferRenderbuffer(GLenum t, GLenum att, GLenum rt, GLuint id)
{
    vt_fbo *f = &fbo[E.fb]; (void)t; (void)rt; if (!E.fb) return;
    if (att == GL_DEPTH_ATTACHMENT || att == GL_DEPTH_STENCIL_ATTACHMENT) f->prof_rb = id;
    if (E.fb == pase_fb && (en_pase || pend)) cerrar_pase();
}
GLenum vk_glCheckFramebufferStatus(GLenum t) { (void)t; return GL_FRAMEBUFFER_COMPLETE; }
/* attachments of a framebuffer: colour image/view/format/size, depth view/format */
static int destino(GLuint id, VkImage *ci, VkImageView *cv, VkFormat *cf, int *w, int *h, VkImageView *dv, VkFormat *df)
{
    *dv = VK_NULL_HANDLE; *df = VK_FORMAT_UNDEFINED;
    if (!id) { *ci = def_img; *cv = def_vista; *cf = VK_FORMAT_R8G8B8A8_UNORM; *w = fw; *h = fh; *dv = def_prof_vista; *df = vk_fmt_prof; return 1; }
    {   vt_fbo *f = &fbo[id]; vt_tex *t = f->col_tex ? &tex[f->col_tex] : NULL;
        if (!t || !t->img) return 0;
        *ci = t->img; *cv = t->vista; *cf = t->fmt; *w = t->w; *h = t->h;
        if (f->prof_rb && rb[f->prof_rb].img) { *dv = rb[f->prof_rb].vista; *df = rb[f->prof_rb].fmt; }
        return 1; }
}
static VkFormat pase_cf, pase_df; static int pase_w, pase_h; static int vk_alias_malo;
static int abrir_pase(void)
{   /* chooses the target; the rendering itself begins in comenzar() */
    VkImage ci; VkImageView cv, dv; VkFormat cf, df; int w, h;
    if ((en_pase || pend) && pase_fb == E.fb) return 1;
    empezar_cb(); cerrar_pase();
    if (!destino(E.fb, &ci, &cv, &cf, &w, &h, &dv, &df)) return 0;
    pend = 1; pend_ccol = pend_cprof = 0; pend_cv = cv; pend_dv = dv;
    if (dv) { int k_; for (k_ = 0; k_ < nprof_pend; k_++) if (prof_pend[k_] == dv) { pend_cprof = 1; prof_pend[k_] = prof_pend[--nprof_pend]; break; } }      /* a deferred depth clear */
    pase_fb = E.fb; pase_cf = cf; pase_df = dv ? df : VK_FORMAT_UNDEFINED; pase_w = w; pase_h = h;
    return 1;
}
static void comenzar(void)
{
    VkRenderingAttachmentInfo ca, da; VkRenderingInfo ri;
    if (!pend) return;
    memset(&ca, 0, sizeof ca); ca.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO; ca.imageView = pend_cv; ca.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    ca.loadOp = pend_ccol ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD; ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE; memcpy(ca.clearValue.color.float32, pend_cc, 16);
    da = ca; da.imageView = pend_dv; da.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL; da.loadOp = pend_cprof ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD; da.clearValue.depthStencil.depth = 1.f; da.clearValue.depthStencil.stencil = 0;
    memset(&ri, 0, sizeof ri); ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO; ri.renderArea.extent.width = (uint32_t)pase_w; ri.renderArea.extent.height = (uint32_t)pase_h; ri.layerCount = 1;
    ri.colorAttachmentCount = 1; ri.pColorAttachments = &ca; if (pend_dv) ri.pDepthAttachment = &da;
    vkCmdBeginRendering(cb[slot], &ri);
    pend = 0; en_pase = 1; dg_pases++; din.ok = 0; pipe_act = VK_NULL_HANDLE;
}

/* ---------------------------------------------------------------- simple state */
void vk_glEnable(GLenum c)
{
    if (c == GL_BLEND) E.blend = 1; else if (c == GL_DEPTH_TEST) E.dtest = 1; else if (c == GL_CULL_FACE) E.cull = 1; else if (c == GL_SCISSOR_TEST) E.scis = 1;
    else if (c == GL_TEXTURE_2D_) E.tex2d = 1;
}
void vk_glDisable(GLenum c)
{
    if (c == GL_BLEND) E.blend = 0; else if (c == GL_DEPTH_TEST) E.dtest = 0; else if (c == GL_CULL_FACE) E.cull = 0; else if (c == GL_SCISSOR_TEST) E.scis = 0;
    else if (c == GL_TEXTURE_2D_) E.tex2d = 0;
}
void vk_glBlendFunc(GLenum s, GLenum d) { E.bs = s; E.bd = d; }
void vk_glBlendEquation(GLenum e) { E.be = e; }
void vk_glDepthFunc(GLenum f) { E.df = f; }
void vk_glDepthMask(GLboolean m) { E.dmask = m != 0; }
void vk_glCullFace(GLenum f) { E.cf = f; }
void vk_glFrontFace(GLenum f) { E.ff = f; }
void vk_glViewport(GLint x, GLint y, GLsizei w, GLsizei h) { E.vp[0] = x; E.vp[1] = y; E.vp[2] = w; E.vp[3] = h; }
void vk_glScissor(GLint x, GLint y, GLsizei w, GLsizei h) { E.sc[0] = x; E.sc[1] = y; E.sc[2] = w; E.sc[3] = h; }
void vk_glClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { E.cc[0] = r; E.cc[1] = g; E.cc[2] = b; E.cc[3] = a; }
void vk_glEnableVertexAttribArray(GLuint i) { if (i < 16) E.at[i].en = 1; }
void vk_glDisableVertexAttribArray(GLuint i) { if (i < 16) E.at[i].en = 0; }
void vk_glVertexAttribPointer(GLuint i, GLint size, GLenum type, GLboolean norm, GLsizei stride, const void *p)
{
    vt_atr *a; if (i >= 16) return; a = &E.at[i];
    a->size = size; a->type = type; a->norm = norm != 0; a->stride = stride; a->b = E.abuf;
    if (E.abuf) { a->off = (uintptr_t)p; a->cli = NULL; } else { a->cli = (const uint8_t *)p; a->off = 0; }
}
void vk_glVertexAttrib4f(GLuint i, GLfloat x, GLfloat y, GLfloat z, GLfloat w) { if (i < 16) { E.cte[i][0] = x; E.cte[i][1] = y; E.cte[i][2] = z; E.cte[i][3] = w; } }
void vk_glVertexAttrib4fv(GLuint i, const GLfloat *v) { if (i < 16) memcpy(E.cte[i], v, 16); }
void vk_glClear(GLbitfield m)
{
    VkClearAttachment ca[2]; VkClearRect cr; int n = 0;
    if (!abrir_pase()) return;
    if (pend) {
        int entero = !E.scis || (E.sc[0] <= 0 && E.sc[1] <= 0 && E.sc[0] + E.sc[2] >= pase_w && E.sc[1] + E.sc[3] >= pase_h);
        if (entero) { if (m & GL_COLOR_BUFFER_BIT) { pend_ccol = 1; memcpy(pend_cc, E.cc, 16); } if ((m & GL_DEPTH_BUFFER_BIT) && pend_dv) pend_cprof = 1; return; }
        comenzar(); }
    if (m & GL_COLOR_BUFFER_BIT) { ca[n].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; ca[n].colorAttachment = 0; memcpy(ca[n].clearValue.color.float32, E.cc, 16); n++; }
    if ((m & GL_DEPTH_BUFFER_BIT) && pase_df != VK_FORMAT_UNDEFINED) { ca[n].aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT; ca[n].colorAttachment = 0; ca[n].clearValue.depthStencil.depth = 1.f; ca[n].clearValue.depthStencil.stencil = 0; n++; }
    if (!n) return;
    if (E.scis) { int x0 = E.sc[0] < 0 ? 0 : E.sc[0], y0 = E.sc[1] < 0 ? 0 : E.sc[1], x1 = E.sc[0] + E.sc[2], y1 = E.sc[1] + E.sc[3];
        if (x1 > pase_w) x1 = pase_w; if (y1 > pase_h) y1 = pase_h; if (x1 <= x0 || y1 <= y0) return;
        cr.rect.offset.x = x0; cr.rect.offset.y = y0; cr.rect.extent.width = (uint32_t)(x1 - x0); cr.rect.extent.height = (uint32_t)(y1 - y0); }
    else { cr.rect.offset.x = cr.rect.offset.y = 0; cr.rect.extent.width = (uint32_t)pase_w; cr.rect.extent.height = (uint32_t)pase_h; }
    cr.baseArrayLayer = 0; cr.layerCount = 1;
    vkCmdClearAttachments(cb[slot], (uint32_t)n, ca, 1, &cr);
}

/* ---------------------------------------------------------------- fixed function (as vgl_gles.c emulates it) */
static void m_id(float *m) { memset(m, 0, 64); m[0] = m[5] = m[10] = m[15] = 1.f; }
static float *m_top(void) { return E.pila[E.mm][E.pn[E.mm]]; }
void vk_glMatrixMode(GLenum m) { E.mm = m == GL_PROJECTION_ ? 1 : 0; }
void vk_glLoadIdentity(void) { m_id(m_top()); }
void vk_glPushMatrix(void) { int *n = &E.pn[E.mm]; if (*n < 7) { memcpy(E.pila[E.mm][*n + 1], E.pila[E.mm][*n], 64); (*n)++; } }
void vk_glPopMatrix(void) { int *n = &E.pn[E.mm]; if (*n > 0) (*n)--; }
void vk_glOrthof(GLfloat l, GLfloat r, GLfloat b, GLfloat t, GLfloat n, GLfloat f)
{
    float o[16], *m = m_top(), res[16]; int i, j, k;
    m_id(o); o[0] = 2.f / (r - l); o[5] = 2.f / (t - b); o[10] = -2.f / (f - n); o[12] = -(r + l) / (r - l); o[13] = -(t + b) / (t - b); o[14] = -(f + n) / (f - n);
    for (i = 0; i < 4; i++) for (j = 0; j < 4; j++) { float s = 0.f; for (k = 0; k < 4; k++) s += m[k * 4 + j] * o[i * 4 + k]; res[i * 4 + j] = s; }
    memcpy(m, res, 64);
}
static int ff_i(GLenum e) { return e == GL_VERTEX_ARRAY_ ? 0 : e == GL_COLOR_ARRAY_ ? 1 : e == GL_TEXTURE_COORD_ARRAY_ ? 2 : -1; }
void vk_glEnableClientState(GLenum e) { int i = ff_i(e); if (i >= 0) E.ffa[i].en = 1; }
void vk_glDisableClientState(GLenum e) { int i = ff_i(e); if (i >= 0) E.ffa[i].en = 0; }
static void ff_p(int i, GLint s, GLenum t, GLsizei st, const void *p) { E.ffa[i].size = s; E.ffa[i].type = t; E.ffa[i].stride = st; E.ffa[i].p = (const uint8_t *)p; }
void vk_glVertexPointer(GLint s, GLenum t, GLsizei st, const void *p) { ff_p(0, s, t, st, p); }
void vk_glColorPointer(GLint s, GLenum t, GLsizei st, const void *p) { ff_p(1, s, t, st, p); }
void vk_glTexCoordPointer(GLint s, GLenum t, GLsizei st, const void *p) { ff_p(2, s, t, st, p); }

/* ---------------------------------------------------------------- shaders and programs */
extern char *vgl_traducir_cg(const char *src, int vertice, int *na, char at[16][16]);      /* vgl_gles.c: Cg -> GLSL ES 1.00 */
void vk_glShaderSource(GLuint s, GLsizei n, const GLchar *const *str, const GLint *len)
{
    vt_sh *x; (void)n; (void)len; if (!s || s >= MAXSH) return; x = &shd[s];
    free(x->src); x->src = NULL; x->na = 0;
    if (x->cg) x->src = vgl_traducir_cg(str[0], x->vert, &x->na, x->at);
    if (!x->src) x->src = strdup(str[0]);
}
void vk_glCompileShader(GLuint s) { (void)s; }
void vk_glAttachShader(GLuint p, GLuint s) { if (p && p < MAXPROG && prog[p].nsh < 4) prog[p].sh[prog[p].nsh++] = s; }
void vk_glBindAttribLocation(GLuint p, GLuint i, const GLchar *nom)
{
    vt_prog *x; int k; if (!p || p >= MAXPROG) return; x = &prog[p];
    for (k = 0; k < x->nba; k++) if (!strcmp(x->ba[k].nom, nom)) break;
    if (k == x->nba) { if (x->nba >= 16) return; x->nba++; }
    x->ba[k].i = i; strncpy(x->ba[k].nom, nom, 23); x->ba[k].nom[23] = 0;
}
/* text helpers */
typedef struct { char *s; size_t n, cap; } tb;
static void tb_put(tb *b, const char *s, size_t n) { if (b->n + n + 1 > b->cap) { b->cap = (b->n + n + 1) * 2 + 1024; b->s = (char *)realloc(b->s, b->cap); } memcpy(b->s + b->n, s, n); b->n += n; b->s[b->n] = 0; }
static void tb_str(tb *b, const char *s) { tb_put(b, s, strlen(s)); }
static int es_id(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }
/* varyings get a location by name, the same in every program */
static char var_nom[32][24]; static int var_n;
static int var_loc(const char *n)
{
    int i; for (i = 0; i < var_n; i++) if (!strcmp(var_nom[i], n)) return i;
    if (var_n < 32) { strncpy(var_nom[var_n], n, 23); return var_n++; } return 31;
}
/* GLSL ES 1.00 (vitaGL translator or the native renderer's own) -> GLSL 450 for glslang's relaxed Vulkan rules */
static char *a_450(const char *src, int vert, vt_prog *p, const char at_cg[16][16], int na_cg)
{
    tb o = { 0 }; const char *q = src; int usados = 0;
    tb_str(&o, "#version 450\n");
    if (!vert) tb_str(&o, "layout(location = 0) out vec4 b3_color;\n");
    while (*q) {
        const char *fin = strchr(q, '\n'); size_t ln = fin ? (size_t)(fin - q) : strlen(q); char linea[512]; const char *l = linea;
        if (ln >= sizeof linea) ln = sizeof linea - 1;
        memcpy(linea, q, ln); linea[ln] = 0; q = fin ? fin + 1 : q + ln;
        while (*l == ' ' || *l == '\t') l++;
        if (!strncmp(l, "#version", 8)) continue;
        if (!strncmp(l, "precision ", 10)) continue;
        if (!strncmp(l, "attribute ", 10) || !strncmp(l, "varying ", 8)) {
            int atr = l[0] == 'a'; char tipo[24], nom[48]; const char *r = l + (atr ? 10 : 8); char t2[160];
            while (*r == ' ') r++;
            if (!strncmp(r, "highp ", 6) || !strncmp(r, "mediump ", 8) || !strncmp(r, "lowp ", 5)) r = strchr(r, ' ') + 1;
            if (sscanf(r, "%23s %47[^; ]", tipo, nom) == 2) {
                if (atr) {      /* location: Cg = parameter order, plain GLSL = glBindAttribLocation, otherwise the next free one */
                    int loc = -1, k;
                    for (k = 0; k < na_cg; k++) if (!strcmp(at_cg[k], nom)) loc = k;
                    if (loc < 0) for (k = 0; k < p->nba; k++) if (!strcmp(p->ba[k].nom, nom)) loc = (int)p->ba[k].i;
                    if (loc < 0) { for (k = 0; k < 16 && (usados >> k & 1); k++) ; loc = k < 16 ? k : 15; }
                    usados |= 1 << loc;
                    if (p->nent < 16) { p->ent[p->nent].loc = loc; p->ent[p->nent].comp = !strcmp(tipo, "float") ? 1 : !strcmp(tipo, "vec2") ? 2 : !strcmp(tipo, "vec3") ? 3 : 4; p->nent++; }
                    snprintf(t2, sizeof t2, "layout(location = %d) in %s %s;\n", loc, tipo, nom);
                } else snprintf(t2, sizeof t2, "layout(location = %d) %s %s %s;\n", var_loc(nom), vert ? "out" : "in", tipo, nom);
                tb_str(&o, t2); continue; }
        }
        {   /* body: texture2D -> texture, gl_FragColor -> b3_color, main -> b3_main in the vertex shader */
            const char *s = linea; while (*s) {
                if (!strncmp(s, "texture2D", 9) && !es_id(s[9]) && (s == linea || !es_id(s[-1]))) { tb_str(&o, "texture"); s += 9; continue; }
                if (!strncmp(s, "gl_FragColor", 12) && !es_id(s[12])) { tb_str(&o, "b3_color"); s += 12; continue; }
                if (vert && !strncmp(s, "void main(", 10)) { tb_str(&o, "void b3_main("); s += 10; continue; }
                tb_put(&o, s, 1); s++; }
            tb_str(&o, "\n"); }
    }
    if (vert) tb_str(&o, "void main() { b3_main(); gl_Position.z = (gl_Position.z + gl_Position.w) * 0.5; }\n");      /* GL depth range [-1,1] -> Vulkan [0,1] */
    return o.s;
}
static VkShaderModule modulo(const uint32_t *c, size_t n)
{
    VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, n, c }; VkShaderModule m = VK_NULL_HANDLE;
    vkCreateShaderModule(dev, &ci, NULL, &m); return m;
}
void vk_glLinkProgram(GLuint id)
{
    vt_prog *p; vt_sh *vs = NULL, *fs = NULL; int i; char *tv, *tf; vkg_out o;
    if (!id || id >= MAXPROG) return; p = &prog[id];
    for (i = 0; i < p->nsh; i++) { vt_sh *s = &shd[p->sh[i]]; if (!s->usado || !s->src) continue; if (s->vert) vs = s; else fs = s; }
    p->ok = 0; p->nent = 0;
    if (!vs || !fs) { snprintf(p->log, sizeof p->log, "faltan shaders"); dg_link_mal++; { static unsigned av; if (av++ < 5) boot_log("VKGL: programa %u sin shaders (nsh=%d)", id, p->nsh); } return; }
    tv = a_450(vs->src, 1, p, (const char (*)[16])vs->at, vs->cg ? vs->na : 0); tf = a_450(fs->src, 0, p, NULL, 0);
    if (!vkg_compilar(tv, tf, &o)) {
        static unsigned nl; snprintf(p->log, sizeof p->log, "%s", o.log);
        if (nl++ < 20) { boot_log("VKGL: programa %u no compila: %.400s", id, o.log); if (nl < 4) { boot_log("VKGL VS: %.1500s", tv); boot_log("VKGL FS: %.1500s", tf); } }
        free(tv); free(tf); dg_link_mal++; return; }
    free(tv); free(tf);
    p->mv = modulo(o.vs, o.nvs); p->mf = modulo(o.fs, o.nfs);
    memcpy(p->uni, o.uni, sizeof o.uni); p->nuni = o.nuni; p->ubo_tam = o.ubo_tam;
    free(p->ubo); p->ubo = p->ubo_tam ? (uint8_t *)calloc(1, (size_t)p->ubo_tam) : NULL; p->sucio = 1; p->ubo_fr = 0;
    {   VkDescriptorSetLayoutBinding bd[VKG_MAX_UNI + 1]; uint32_t nb = 0; VkDescriptorSetLayoutCreateInfo dl; VkPipelineLayoutCreateInfo li;
        if (p->ubo_tam) { bd[nb].binding = 0; bd[nb].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; bd[nb].descriptorCount = 1; bd[nb].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT; bd[nb].pImmutableSamplers = NULL; nb++; }
        for (i = 0; i < p->nuni; i++) {
            const vkg_uni *u = &p->uni[i]; p->unidad[i] = 0;
            if (!u->muestreador) continue;
            if (!strncmp(u->nombre, "tx", 2) && u->nombre[2] >= '0' && u->nombre[2] <= '9') p->unidad[i] = u->nombre[2] - '0';      /* vitaGL: txN -> unit N */
            bd[nb].binding = (uint32_t)u->binding; bd[nb].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; bd[nb].descriptorCount = 1; bd[nb].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_VERTEX_BIT; bd[nb].pImmutableSamplers = NULL; nb++; }
        memset(&dl, 0, sizeof dl); dl.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO; dl.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR; dl.bindingCount = nb; dl.pBindings = bd;
        vkCreateDescriptorSetLayout(dev, &dl, NULL, &p->dsl);
        memset(&li, 0, sizeof li); li.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO; li.setLayoutCount = 1; li.pSetLayouts = &p->dsl;
        vkCreatePipelineLayout(dev, &li, NULL, &p->pl); }
    vkg_liberar(&o);
    p->ok = 1; p->gen++; dg_link_ok++;
}
void vk_glUseProgram(GLuint p) { E.prog = p < MAXPROG ? p : 0; }
void vk_glGetProgramiv(GLuint p, GLenum e, GLint *v) { *v = 0; if (p && p < MAXPROG) { if (e == GL_LINK_STATUS) *v = prog[p].ok; else if (e == GL_INFO_LOG_LENGTH) *v = (GLint)strlen(prog[p].log) + 1; } }
void vk_glGetShaderiv(GLuint s, GLenum e, GLint *v) { (void)s; *v = e == GL_COMPILE_STATUS ? GL_TRUE : 0; }
void vk_glGetShaderInfoLog(GLuint s, GLsizei n, GLsizei *l, GLchar *b) { (void)s; if (n > 0) b[0] = 0; if (l) *l = 0; }
void vk_glGetProgramInfoLog(GLuint p, GLsizei n, GLsizei *l, GLchar *b) { if (n <= 0) return; snprintf(b, (size_t)n, "%s", (p && p < MAXPROG) ? prog[p].log : ""); if (l) *l = (GLsizei)strlen(b); }
GLint vk_glGetUniformLocation(GLuint id, const GLchar *nm)
{
    vt_prog *p; char base[40]; int el = 0, i; const char *br;
    if (!id || id >= MAXPROG) return -1; p = &prog[id];
    br = strchr(nm, '['); if (br) { size_t l = (size_t)(br - nm); if (l >= sizeof base) l = sizeof base - 1; memcpy(base, nm, l); base[l] = 0; el = atoi(br + 1); }
    else { strncpy(base, nm, sizeof base - 1); base[sizeof base - 1] = 0; }
    for (i = 0; i < p->nuni; i++) if (!strcmp(p->uni[i].nombre, base)) return (GLint)((i + 1) * 4096 + el);
    return -1;
}
static void uni_escribir(GLint loc, const void *d, int bytes_por, int n)
{
    vt_prog *p = &prog[E.prog]; int i = loc / 4096 - 1, el = loc % 4096, k; vkg_uni *u;
    if (!E.prog || loc < 4096 || i >= p->nuni || !p->ubo) return;
    u = &p->uni[i]; if (u->muestreador) return;
    for (k = 0; k < n && el + k < u->n; k++) { int o = u->desp + (el + k) * u->paso; if (o + bytes_por <= p->ubo_tam) memcpy(p->ubo + o, (const uint8_t *)d + k * bytes_por, (size_t)bytes_por); }
    p->sucio = 1;
}
void vk_glUniform4fv(GLint l, GLsizei n, const GLfloat *v) { uni_escribir(l, v, 16, n); }
void vk_glUniform1f(GLint l, GLfloat x) { uni_escribir(l, &x, 4, 1); }
void vk_glUniform1i(GLint l, GLint x)
{
    vt_prog *p = &prog[E.prog]; int i = l / 4096 - 1;
    if (!E.prog || l < 4096 || i >= p->nuni) return;
    if (p->uni[i].muestreador) p->unidad[i] = x & 15; else { float f = (float)x; uni_escribir(l, &f, 4, 1); }
}

/* ---------------------------------------------------------------- pipelines */
typedef struct { uint64_t clave; VkPipeline p; } vt_pipe;
#define NPIPE 4096
static vt_pipe pipes[NPIPE]; static unsigned npipes;
static VkFormat formato_atr(GLint size, GLenum t, int norm)
{
    switch (t) {
    case GL_FLOAT: return size == 1 ? VK_FORMAT_R32_SFLOAT : size == 2 ? VK_FORMAT_R32G32_SFLOAT : size == 3 ? VK_FORMAT_R32G32B32_SFLOAT : VK_FORMAT_R32G32B32A32_SFLOAT;
    case GL_UNSIGNED_BYTE: return norm ? (size == 1 ? VK_FORMAT_R8_UNORM : size == 2 ? VK_FORMAT_R8G8_UNORM : size == 3 ? VK_FORMAT_R8G8B8_UNORM : VK_FORMAT_R8G8B8A8_UNORM)
                                       : (size == 1 ? VK_FORMAT_R8_USCALED : size == 2 ? VK_FORMAT_R8G8_USCALED : size == 3 ? VK_FORMAT_R8G8B8_USCALED : VK_FORMAT_R8G8B8A8_USCALED);
    case GL_BYTE: return norm ? (size == 1 ? VK_FORMAT_R8_SNORM : size == 2 ? VK_FORMAT_R8G8_SNORM : size == 3 ? VK_FORMAT_R8G8B8_SNORM : VK_FORMAT_R8G8B8A8_SNORM)
                              : (size == 1 ? VK_FORMAT_R8_SSCALED : size == 2 ? VK_FORMAT_R8G8_SSCALED : size == 3 ? VK_FORMAT_R8G8B8_SSCALED : VK_FORMAT_R8G8B8A8_SSCALED);
    case GL_UNSIGNED_SHORT: return norm ? (size == 1 ? VK_FORMAT_R16_UNORM : size == 2 ? VK_FORMAT_R16G16_UNORM : size == 3 ? VK_FORMAT_R16G16B16_UNORM : VK_FORMAT_R16G16B16A16_UNORM)
                                        : (size == 1 ? VK_FORMAT_R16_USCALED : size == 2 ? VK_FORMAT_R16G16_USCALED : size == 3 ? VK_FORMAT_R16G16B16_USCALED : VK_FORMAT_R16G16B16A16_USCALED);
    case GL_SHORT: return norm ? (size == 1 ? VK_FORMAT_R16_SNORM : size == 2 ? VK_FORMAT_R16G16_SNORM : size == 3 ? VK_FORMAT_R16G16B16_SNORM : VK_FORMAT_R16G16B16A16_SNORM)
                               : (size == 1 ? VK_FORMAT_R16_SSCALED : size == 2 ? VK_FORMAT_R16G16_SSCALED : size == 3 ? VK_FORMAT_R16G16B16_SSCALED : VK_FORMAT_R16G16B16A16_SSCALED);
    }
    return VK_FORMAT_R32G32B32A32_SFLOAT;
}
static uint32_t tam_tipo(GLenum t) { return (t == GL_FLOAT || t == GL_INT || t == GL_UNSIGNED_INT || t == GL_FIXED) ? 4u : (t == GL_SHORT || t == GL_UNSIGNED_SHORT) ? 2u : 1u; }
static VkBlendFactor factor(GLenum f)
{
    switch (f) { case GL_ZERO: return VK_BLEND_FACTOR_ZERO; case GL_ONE: return VK_BLEND_FACTOR_ONE; case GL_SRC_COLOR: return VK_BLEND_FACTOR_SRC_COLOR; case GL_ONE_MINUS_SRC_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case GL_SRC_ALPHA: return VK_BLEND_FACTOR_SRC_ALPHA; case GL_ONE_MINUS_SRC_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA; case GL_DST_ALPHA: return VK_BLEND_FACTOR_DST_ALPHA;
    case GL_ONE_MINUS_DST_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA; case GL_DST_COLOR: return VK_BLEND_FACTOR_DST_COLOR; case GL_ONE_MINUS_DST_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case GL_SRC_ALPHA_SATURATE: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE; case GL_CONSTANT_COLOR: return VK_BLEND_FACTOR_CONSTANT_COLOR; case GL_ONE_MINUS_CONSTANT_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
    case GL_CONSTANT_ALPHA: return VK_BLEND_FACTOR_CONSTANT_ALPHA; case GL_ONE_MINUS_CONSTANT_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA; }
    return VK_BLEND_FACTOR_ONE;
}
static VkBlendOp operacion(GLenum e) { return e == GL_FUNC_SUBTRACT ? VK_BLEND_OP_SUBTRACT : e == GL_FUNC_REVERSE_SUBTRACT ? VK_BLEND_OP_REVERSE_SUBTRACT : e == GL_MIN ? VK_BLEND_OP_MIN : e == GL_MAX ? VK_BLEND_OP_MAX : VK_BLEND_OP_ADD; }
static VkCompareOp comparacion(GLenum f) { return f == GL_NEVER ? VK_COMPARE_OP_NEVER : f == GL_LESS ? VK_COMPARE_OP_LESS : f == GL_EQUAL ? VK_COMPARE_OP_EQUAL : f == GL_LEQUAL ? VK_COMPARE_OP_LESS_OR_EQUAL : f == GL_GREATER ? VK_COMPARE_OP_GREATER : f == GL_NOTEQUAL ? VK_COMPARE_OP_NOT_EQUAL : f == GL_GEQUAL ? VK_COMPARE_OP_GREATER_OR_EQUAL : VK_COMPARE_OP_ALWAYS; }
static VkPrimitiveTopology topologia(GLenum m) { return m == GL_POINTS ? VK_PRIMITIVE_TOPOLOGY_POINT_LIST : m == GL_LINES ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST : m == GL_LINE_STRIP ? VK_PRIMITIVE_TOPOLOGY_LINE_STRIP : m == GL_TRIANGLE_STRIP ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP : m == GL_TRIANGLE_FAN ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST; }
static int clase_top(VkPrimitiveTopology t) { return t == VK_PRIMITIVE_TOPOLOGY_POINT_LIST ? 0 : (t == VK_PRIMITIVE_TOPOLOGY_LINE_LIST || t == VK_PRIMITIVE_TOPOLOGY_LINE_STRIP) ? 1 : 2; }
static uint64_t mezcla(uint64_t h, uint64_t v) { h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2); return h; }
/* vertex input of the current draw: for each shader input, format and stride (stride 0 = constant attribute) */
typedef struct { VkFormat f; uint32_t paso; } vt_ent;
static VkPipeline pipeline(vt_prog *p, GLuint pid, const vt_ent *ent, VkPrimitiveTopology top)
{
    uint64_t k = 1469598103934665603ull; int i; unsigned h, j;
    k = mezcla(k, pid); k = mezcla(k, (uint64_t)p->gen); k = mezcla(k, (uint64_t)clase_top(top));
    for (i = 0; i < p->nent; i++) k = mezcla(k, (uint64_t)ent[i].f << 32 | ent[i].paso);
    k = mezcla(k, E.blend ? ((uint64_t)E.bs << 40 | (uint64_t)E.bd << 20 | E.be) : 0); k = mezcla(k, (uint64_t)pase_cf << 32 | (uint32_t)pase_df);
    h = (unsigned)(k ^ (k >> 32)) & (NPIPE - 1u);
    for (j = 0; j < NPIPE; j++) { vt_pipe *e = &pipes[(h + j) & (NPIPE - 1u)]; if (!e->p) break; if (e->clave == k) return e->p; }
    {   VkPipelineShaderStageCreateInfo st[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, p->mv, "main", NULL },
                                                  { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, p->mf, "main", NULL } };
        VkVertexInputBindingDescription vb[16]; VkVertexInputAttributeDescription va[16];
        VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, NULL, 0, (uint32_t)p->nent, vb, (uint32_t)p->nent, va };
        VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0, top, VK_FALSE };
        VkPipelineViewportStateCreateInfo vs = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, NULL, 1, NULL };
        VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, NULL, 0, VK_FALSE, VK_FALSE, VK_POLYGON_MODE_FILL, VK_CULL_MODE_NONE, VK_FRONT_FACE_CLOCKWISE, VK_FALSE, 0, 0, 0, 1.f };
        VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, NULL, 0, VK_SAMPLE_COUNT_1_BIT, VK_FALSE, 0, NULL, VK_FALSE, VK_FALSE };
        VkPipelineDepthStencilStateCreateInfo ds; VkPipelineColorBlendAttachmentState ba; VkPipelineColorBlendStateCreateInfo cbs;
        VkDynamicState dy[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_CULL_MODE, VK_DYNAMIC_STATE_FRONT_FACE, VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE,
                                VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE, VK_DYNAMIC_STATE_DEPTH_COMPARE_OP, VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY };
        VkPipelineDynamicStateCreateInfo dsi = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, 8, dy };
        VkPipelineRenderingCreateInfo rci = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, NULL, 0, 1, &pase_cf, pase_df, VK_FORMAT_UNDEFINED };
        VkGraphicsPipelineCreateInfo gi; VkPipeline nuevo = VK_NULL_HANDLE;
        for (i = 0; i < p->nent; i++) { vb[i].binding = (uint32_t)i; vb[i].stride = ent[i].paso; vb[i].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
            va[i].location = (uint32_t)p->ent[i].loc; va[i].binding = (uint32_t)i; va[i].format = ent[i].f; va[i].offset = 0; }
        memset(&ds, 0, sizeof ds); ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO; ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL; ds.maxDepthBounds = 1.f;
        memset(&ba, 0, sizeof ba); ba.colorWriteMask = 0xF;
        if (E.blend) { ba.blendEnable = VK_TRUE; ba.srcColorBlendFactor = ba.srcAlphaBlendFactor = factor(E.bs); ba.dstColorBlendFactor = ba.dstAlphaBlendFactor = factor(E.bd); ba.colorBlendOp = ba.alphaBlendOp = operacion(E.be); }
        memset(&cbs, 0, sizeof cbs); cbs.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO; cbs.attachmentCount = 1; cbs.pAttachments = &ba;
        memset(&gi, 0, sizeof gi); gi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO; gi.pNext = &rci; gi.stageCount = 2; gi.pStages = st; gi.pVertexInputState = &vi;
        gi.pInputAssemblyState = &ia; gi.pViewportState = &vs; gi.pRasterizationState = &rs; gi.pMultisampleState = &ms; gi.pDepthStencilState = &ds; gi.pColorBlendState = &cbs;
        gi.pDynamicState = &dsi; gi.layout = p->pl;
        if (vkCreateGraphicsPipelines(dev, pcache, 1, &gi, NULL, &nuevo) != VK_SUCCESS) { static unsigned av; if (av++ < 10) boot_log("VKGL: pipeline sin crear (programa %u)", pid); return VK_NULL_HANDLE; }
        if (npipes < NPIPE * 3 / 4) { for (j = 0; j < NPIPE; j++) { vt_pipe *e = &pipes[(h + j) & (NPIPE - 1u)]; if (!e->p) { e->clave = k; e->p = nuevo; npipes++; break; } } }
        {   static unsigned np_; if ((++np_ % 50u) == 0) boot_log("VKGL: %u pipelines", np_); }
        return nuevo; }
}

/* ---------------------------------------------------------------- draws */
static vt_prog ff_prog_; static int ff_listo;
static void ff_crear(void);
static void dibujar(GLenum modo, GLint first, GLsizei n, int elementos, GLenum ti, const void *idx)
{
    vt_prog *p; GLuint pid = E.prog; vt_ent ent[16]; VkBuffer vbs[16]; VkDeviceSize vos[16]; int i, ff = 0; uint32_t vmin = 0, vmax = 0;
    VkPrimitiveTopology top = topologia(modo); VkPipeline pp;
    if (n <= 0) return;
    dg_dib++;
    if (!pid) { if (!ff_listo) ff_crear(); p = &ff_prog_; ff = 1; pid = 0xFFFF; } else p = &prog[pid];
    if (!p->ok) { dg_noprog++; return; }
    if (!abrir_pase()) { dg_nopase++; return; }
    comenzar();
    /* index range (client vertex arrays are copied from vmin to vmax) */
    if (elementos) {
        if (!E.ebuf) { GLsizei q; vmin = 0xFFFFFFFFu; vmax = 0;
            if (ti == GL_UNSIGNED_SHORT) { const uint16_t *s = (const uint16_t *)idx; for (q = 0; q < n; q++) { if (s[q] < vmin) vmin = s[q]; if (s[q] > vmax) vmax = s[q]; } }
            else if (ti == GL_UNSIGNED_INT) { const uint32_t *s = (const uint32_t *)idx; for (q = 0; q < n; q++) { if (s[q] < vmin) vmin = s[q]; if (s[q] > vmax) vmax = s[q]; } }
            else { const uint8_t *s = (const uint8_t *)idx; for (q = 0; q < n; q++) { if (s[q] < vmin) vmin = s[q]; if (s[q] > vmax) vmax = s[q]; } } }
        else { vmin = 0; vmax = 0; }      /* index buffer: client arrays not expected (the recorder makes those synchronous) */
    } else { vmin = (uint32_t)first; vmax = (uint32_t)(first + n - 1); }
    /* vertex inputs */
    for (i = 0; i < p->nent; i++) {
        int loc = p->ent[i].loc;
        if (ff) {      /* 0 = position, 1 = colour, 2 = texcoord */
            int k = loc; if (E.ffa[k].en && E.ffa[k].p) { uint32_t el = (uint32_t)E.ffa[k].size * tam_tipo(E.ffa[k].type), st = E.ffa[k].stride ? (uint32_t)E.ffa[k].stride : el, by = (vmax - vmin) * st + el, o = ring_alloc(by, 16);
                    memcpy(ring[slot].p + o, E.ffa[k].p + (size_t)vmin * st, by); vbs[i] = ring[slot].b; vos[i] = o - (VkDeviceSize)vmin * st; ent[i].f = formato_atr(E.ffa[k].size, E.ffa[k].type, E.ffa[k].type != GL_FLOAT); ent[i].paso = st;
                    if (vos[i] > o) { /* negative offset: copy from 0 */ uint32_t by2 = vmax * st + el, o2 = ring_alloc(by2, 16); memcpy(ring[slot].p + o2, E.ffa[k].p, by2); vos[i] = o2; } }
            else { float c[4] = { 1.f, 1.f, 1.f, 1.f }; uint32_t o = ring_alloc(16, 16); memcpy(ring[slot].p + o, c, 16); vbs[i] = ring[slot].b; vos[i] = o; ent[i].f = VK_FORMAT_R32G32B32A32_SFLOAT; ent[i].paso = 0; }
            continue; }
        if (loc < 16 && E.at[loc].en) {
            vt_atr *a = &E.at[loc]; uint32_t el = (uint32_t)a->size * tam_tipo(a->type), st = a->stride ? (uint32_t)a->stride : el;
            ent[i].f = formato_atr(a->size, a->type, a->norm); ent[i].paso = st;
            if (a->b && buf[a->b].b) { vbs[i] = buf[a->b].b; vos[i] = a->off; }
            else if (a->cli) { uint32_t by = (vmax - vmin) * st + el, o = ring_alloc(by + 16u, 16);
                memcpy(ring[slot].p + o, a->cli + (size_t)vmin * st, by);
                if ((VkDeviceSize)vmin * st <= o) { vbs[i] = ring[slot].b; vos[i] = o - (VkDeviceSize)vmin * st; }
                else { uint32_t by2 = vmax * st + el, o2 = ring_alloc(by2, 16); memcpy(ring[slot].p + o2, a->cli, by2); vbs[i] = ring[slot].b; vos[i] = o2; } }
            else { uint32_t o = ring_alloc(16, 16); memset(ring[slot].p + o, 0, 16); vbs[i] = ring[slot].b; vos[i] = o; ent[i].f = VK_FORMAT_R32G32B32A32_SFLOAT; ent[i].paso = 0; }
        } else { uint32_t o = ring_alloc(16, 16); memcpy(ring[slot].p + o, loc < 16 ? E.cte[loc] : E.cte[0], 16); vbs[i] = ring[slot].b; vos[i] = o; ent[i].f = VK_FORMAT_R32G32B32A32_SFLOAT; ent[i].paso = 0; }
    }
    if (ff) {      /* MVP = projection * modelview; texturing on/off */
        float *mv = E.pila[0][E.pn[0]], *pr = E.pila[1][E.pn[1]], m[16]; int a, b, c;
        for (a = 0; a < 4; a++) for (b = 0; b < 4; b++) { float s = 0.f; for (c = 0; c < 4; c++) s += pr[c * 4 + b] * mv[a * 4 + c]; m[a * 4 + b] = s; }
        if (p->ubo && p->ubo_tam >= 80) { memcpy(p->ubo, m, 64); { float t[4] = { E.tex2d ? 1.f : 0.f, 0, 0, 0 }; memcpy(p->ubo + 64, t, 16); } p->sucio = 1; }
    }
    pp = pipeline(p, pid, ent, top);
    if (!pp) { dg_nopipe++; return; }
    if (pp != pipe_act) { vkCmdBindPipeline(cb[slot], VK_PIPELINE_BIND_POINT_GRAPHICS, pp); pipe_act = pp; }
    /* dynamic state */
    {   VkViewport v = { (float)E.vp[0], (float)E.vp[1], (float)E.vp[2], (float)E.vp[3], 0.f, 1.f }; VkRect2D s;
        if (E.scis) { int x0 = E.sc[0] < 0 ? 0 : E.sc[0], y0 = E.sc[1] < 0 ? 0 : E.sc[1], x1 = E.sc[0] + E.sc[2], y1 = E.sc[1] + E.sc[3]; if (x1 > pase_w) x1 = pase_w; if (y1 > pase_h) y1 = pase_h;
            if (x1 <= x0 || y1 <= y0) { dg_vacio++; return; } s.offset.x = x0; s.offset.y = y0; s.extent.width = (uint32_t)(x1 - x0); s.extent.height = (uint32_t)(y1 - y0); }
        else { s.offset.x = s.offset.y = 0; s.extent.width = (uint32_t)pase_w; s.extent.height = (uint32_t)pase_h; }
        if (v.width <= 0.f) v.width = 1.f; if (v.height <= 0.f) v.height = 1.f;
        if (!din.ok || memcmp(&v, &din.vp, sizeof v)) { vkCmdSetViewport(cb[slot], 0, 1, &v); din.vp = v; }
        if (!din.ok || memcmp(&s, &din.sc, sizeof s)) { vkCmdSetScissor(cb[slot], 0, 1, &s); din.sc = s; }
        {   int cull = E.cull ? (E.cf == GL_FRONT ? VK_CULL_MODE_FRONT_BIT : E.cf == GL_BACK ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_FRONT_AND_BACK) : VK_CULL_MODE_NONE;
            int fr = E.ff == GL_CW ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE;      /* mirrored: GL CCW = Vulkan CW (same memory layout, y down) */
            int dt = E.dtest && pase_df != VK_FORMAT_UNDEFINED, dw = dt && E.dmask, op = (int)comparacion(E.df);
            if (!din.ok || cull != din.cull) { vkCmdSetCullMode(cb[slot], (VkCullModeFlags)cull); din.cull = cull; }
            if (!din.ok || fr != din.ff) { vkCmdSetFrontFace(cb[slot], (VkFrontFace)fr); din.ff = fr; }
            if (!din.ok || dt != din.dt) { vkCmdSetDepthTestEnable(cb[slot], (VkBool32)dt); din.dt = dt; }
            if (!din.ok || dw != din.dw) { vkCmdSetDepthWriteEnable(cb[slot], (VkBool32)dw); din.dw = dw; }
            if (!din.ok || op != din.op) { vkCmdSetDepthCompareOp(cb[slot], (VkCompareOp)op); din.op = op; }
            if (!din.ok || (int)top != din.top) { vkCmdSetPrimitiveTopology(cb[slot], top); din.top = (int)top; }
            din.ok = 1; }
    }
    /* uniforms + textures through push descriptors */
    {   VkWriteDescriptorSet w[VKG_MAX_UNI + 1]; VkDescriptorBufferInfo bi; VkDescriptorImageInfo ii[VKG_MAX_UNI]; uint32_t nw = 0;
        if (p->ubo_tam) {
            if (p->sucio || p->ubo_fr != vk_fr) { p->ubo_off = ring_alloc((uint32_t)p->ubo_tam, 256); memcpy(ring[slot].p + p->ubo_off, p->ubo, (size_t)p->ubo_tam); p->sucio = 0; p->ubo_fr = vk_fr; }
            bi.buffer = ring[slot].b; bi.offset = p->ubo_off; bi.range = (VkDeviceSize)p->ubo_tam;
            memset(&w[nw], 0, sizeof w[nw]); w[nw].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[nw].dstBinding = 0; w[nw].descriptorCount = 1; w[nw].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; w[nw].pBufferInfo = &bi; nw++; }
        for (i = 0; i < p->nuni; i++) { const vkg_uni *u = &p->uni[i]; vt_tex *t; if (!u->muestreador) continue;
            t = &tex[E.tu[p->unidad[i] & 15]];
            if (!t->img) { static vt_tex negra; static int hecha; if (!hecha) { negra.usado = 1; hecha = 1; } t = &tex[0]; if (!t->img) { /* unit without a texture: a 1x1 black one */ uint32_t z = 0xFF000000u; GLuint sv = E.tu[E.unidad]; E.tu[E.unidad] = 0;
                    tex[0].usado = 1; tex[0].min = tex[0].mag = GL_NEAREST; tex[0].ws = tex[0].wt = GL_CLAMP_TO_EDGE; vk_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &z); E.tu[E.unidad] = sv; if (!abrir_pase()) return; comenzar(); } }
            if (t->alias_def && pase_fb == 0) { vk_alias_malo = 1; t->alias_def = 0; boot_log("VKGL: la copia de pantalla se lee mientras se dibuja en la pantalla: copia de verdad desde ahora"); }
            ii[i].sampler = muestreador(t); ii[i].imageView = t->alias_def ? def_vista : t->vista; ii[i].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
            memset(&w[nw], 0, sizeof w[nw]); w[nw].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[nw].dstBinding = (uint32_t)u->binding; w[nw].descriptorCount = 1; w[nw].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w[nw].pImageInfo = &ii[i]; nw++; }
        if (nw) vkCmdPushDescriptorSetKHR(cb[slot], VK_PIPELINE_BIND_POINT_GRAPHICS, p->pl, 0, nw, w);
    }
    if (p->nent) vkCmdBindVertexBuffers(cb[slot], 0, (uint32_t)p->nent, vbs, vos);
    if (elementos) {
        VkIndexType it = ti == GL_UNSIGNED_INT ? VK_INDEX_TYPE_UINT32 : ti == GL_UNSIGNED_BYTE ? VK_INDEX_TYPE_UINT8_EXT : VK_INDEX_TYPE_UINT16;
        uint32_t isz = ti == GL_UNSIGNED_INT ? 4u : ti == GL_UNSIGNED_BYTE ? 1u : 2u;
        if (E.ebuf && buf[E.ebuf].b) vkCmdBindIndexBuffer(cb[slot], buf[E.ebuf].b, (VkDeviceSize)(uintptr_t)idx, it);
        else { uint32_t o = ring_alloc((uint32_t)n * isz, 4); memcpy(ring[slot].p + o, idx, (size_t)n * isz); vkCmdBindIndexBuffer(cb[slot], ring[slot].b, o, it); }
        vkCmdDrawIndexed(cb[slot], (uint32_t)n, 1, 0, 0, 0);
    } else vkCmdDraw(cb[slot], (uint32_t)n, 1, (uint32_t)first, 0);
}
void vk_glDrawArrays(GLenum m, GLint f, GLsizei n) { if (vk_ok) { double t0_ = ahora_ms(); dibujar(m, f, n, 0, 0, NULL); dg_dib_ms += ahora_ms() - t0_; } }
void vk_glDrawElements(GLenum m, GLsizei n, GLenum t, const GLvoid *p) { if (vk_ok) { double t0_ = ahora_ms(); dibujar(m, 0, n, 1, t, p); dg_dib_ms += ahora_ms() - t0_; } }

/* fixed function program: position, colour, texcoord; uniform M (mvp) and T.x (texturing) */
static void ff_crear(void)
{
    static const char vs[] = "#version 100\nattribute vec4 aPos;\nattribute vec4 aCol;\nattribute vec4 aTex;\nuniform mat4 M;\nvarying vec4 vCol;\nvarying vec4 vUv;\n"
        "void main() { gl_Position = M * aPos; vCol = aCol; vUv = aTex; }\n";
    static const char fs[] = "#version 100\nprecision mediump float;\nuniform sampler2D tx0;\nuniform vec4 T;\nvarying vec4 vCol;\nvarying vec4 vUv;\n"
        "void main() { vec4 c = vCol; if (T.x > 0.5) c *= texture2D(tx0, vUv.xy); gl_FragColor = c; }\n";
    vt_prog *p = &ff_prog_; char *tv, *tf; vkg_out o; int i;
    ff_listo = 1; memset(p, 0, sizeof *p); p->usado = 1;
    p->nba = 3; p->ba[0].i = 0; strcpy(p->ba[0].nom, "aPos"); p->ba[1].i = 1; strcpy(p->ba[1].nom, "aCol"); p->ba[2].i = 2; strcpy(p->ba[2].nom, "aTex");
    tv = a_450(vs, 1, p, NULL, 0); tf = a_450(fs, 0, p, NULL, 0);
    if (!vkg_compilar(tv, tf, &o)) { boot_log("VKGL: el programa fijo no compila: %s", o.log); free(tv); free(tf); return; }
    free(tv); free(tf);
    p->mv = modulo(o.vs, o.nvs); p->mf = modulo(o.fs, o.nfs); memcpy(p->uni, o.uni, sizeof o.uni); p->nuni = o.nuni; p->ubo_tam = o.ubo_tam < 80 ? 80 : o.ubo_tam;
    p->ubo = (uint8_t *)calloc(1, (size_t)p->ubo_tam);
    {   VkDescriptorSetLayoutBinding bd[4]; uint32_t nb = 0; VkDescriptorSetLayoutCreateInfo dl; VkPipelineLayoutCreateInfo li;
        bd[nb].binding = 0; bd[nb].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; bd[nb].descriptorCount = 1; bd[nb].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT; bd[nb].pImmutableSamplers = NULL; nb++;
        for (i = 0; i < p->nuni; i++) if (p->uni[i].muestreador) { bd[nb].binding = (uint32_t)p->uni[i].binding; bd[nb].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; bd[nb].descriptorCount = 1; bd[nb].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT; bd[nb].pImmutableSamplers = NULL; nb++; }
        memset(&dl, 0, sizeof dl); dl.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO; dl.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR; dl.bindingCount = nb; dl.pBindings = bd;
        vkCreateDescriptorSetLayout(dev, &dl, NULL, &p->dsl);
        memset(&li, 0, sizeof li); li.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO; li.setLayoutCount = 1; li.pSetLayouts = &p->dsl;
        vkCreatePipelineLayout(dev, &li, NULL, &p->pl); }
    {   int k; for (k = 0; k < p->nuni; k++) if (!strcmp(p->uni[k].nombre, "T") && p->uni[k].desp != 64) boot_log("VKGL: programa fijo: T en %d (se esperaba 64)", p->uni[k].desp); }
    vkg_liberar(&o); p->ok = 1; p->gen = 1;
}

/* ---------------------------------------------------------------- queries, read-back, finish */
void vk_glGetIntegerv(GLenum e, GLint *v)
{
    switch (e) { case GL_FRAMEBUFFER_BINDING: *v = (GLint)E.fb; break; case GL_ARRAY_BUFFER_BINDING: *v = (GLint)E.abuf; break; case GL_ELEMENT_ARRAY_BUFFER_BINDING: *v = (GLint)E.ebuf; break;
    case GL_CURRENT_PROGRAM: *v = (GLint)E.prog; break; case GL_VIEWPORT: memcpy(v, E.vp, 16); break; case GL_MAX_VERTEX_ATTRIBS: *v = 16; break; case GL_MAX_TEXTURE_SIZE: *v = 4096; break;
    default: *v = 0; break; }
}
void vk_glReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum t, void *d)
{
    VkImage ci; VkImageView cv, dv; VkFormat cf, df; int fwd, fhd; uint32_t n = (uint32_t)w * (uint32_t)h * 4u, o; (void)f; (void)t;
    if (!vk_ok || w <= 0 || h <= 0 || !destino(E.fb, &ci, &cv, &cf, &fwd, &fhd, &dv, &df)) return;
    empezar_cb(); cerrar_pase();
    o = ring_alloc(n, 16);
    {   VkBufferImageCopy c = { o, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { x, y, 0 }, { (uint32_t)w, (uint32_t)h, 1 } };
        vkCmdCopyImageToBuffer(cb[slot], ci, VK_IMAGE_LAYOUT_GENERAL, ring[slot].b, 1, &c); barrera_total(); }
    enviar_y_esperar();
    memcpy(d, ring[slot].p + o, n);
    if (cf == VK_FORMAT_B8G8R8A8_UNORM) { uint8_t *q = (uint8_t *)d; uint32_t i; for (i = 0; i < n; i += 4) { uint8_t z = q[i]; q[i] = q[i + 2]; q[i + 2] = z; } }
}
void vk_glFinish(void) { if (vk_ok && grabando) enviar_y_esperar(); }
/* copy of the screen's game area into a framebuffer's colour texture (the speed blur reads the screen) */
void vk_vgl_copiar_pantalla(GLuint dst_fbo, int x0, int y0, int x1, int y1, int dw, int dh)
{
    vt_fbo *f; vt_tex *t; VkImageBlit b;
    if (!vk_ok || !dst_fbo || dst_fbo >= MAXFBO) return;
    f = &fbo[dst_fbo]; t = f->col_tex ? &tex[f->col_tex] : NULL; if (!t || !t->img) return;
    {   /* (11-dic) a 1:1 copy of the whole screen image (640x480 screen buffer): the texture is sampled from the screen image itself, no copy
         * (2.4 ms of GPU a frame). Off if a draw into the screen ever samples it (feedback) or B3_VK_COPIA=1 */
        static int on_ = -1; if (on_ < 0) on_ = !getenv("B3_VK_COPIA");
        t->alias_def = on_ && !vk_alias_malo && x0 == 0 && y0 == 0 && x1 == fw && y1 == fh && dw == fw && dh == fh && t->w == fw && t->h == fh && t->fmt == VK_FORMAT_R8G8B8A8_UNORM;
        if (t->alias_def) { cerrar_pase(); return; } }
    empezar_cb(); cerrar_pase();
    memset(&b, 0, sizeof b);
    b.srcSubresource.aspectMask = b.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; b.srcSubresource.layerCount = b.dstSubresource.layerCount = 1;
    b.srcOffsets[0].x = x0; b.srcOffsets[0].y = y0; b.srcOffsets[1].x = x1; b.srcOffsets[1].y = y1; b.srcOffsets[1].z = 1;
    b.dstOffsets[1].x = dw; b.dstOffsets[1].y = dh; b.dstOffsets[1].z = 1;
    vkCmdBlitImage(cb[slot], def_img, VK_IMAGE_LAYOUT_GENERAL, t->img, VK_IMAGE_LAYOUT_GENERAL, 1, &b, VK_FILTER_LINEAR);
    barrera_total();
}

/* ---------------------------------------------------------------- frame end: screen */
/* (11-dic) fps counter on the Vulkan path, as the GLES presenter draws it (B3_HUDFPS=1 or gamedata/fps.on): seven-segment digits as
 * clears into the game image before the blit to the screen (so screenshots show it too), top-left of its 4:3 picture */
static void vk_hud_fps(void)
{
    static int on_ = -1; static unsigned fr_, f0_; static double t0_; static float fps_;
    double a_ = ahora_ms(); fr_++;
    if (on_ < 0 || (fr_ & 63u) == 0) { FILE *ff = fopen("fps.on", "r"); on_ = getenv("B3_HUDFPS") || ff; if (ff) fclose(ff); }
    if (!t0_) { t0_ = a_; f0_ = fr_; }
    if (a_ - t0_ >= 1000.0) { fps_ = (float)(fr_ - f0_) * 1000.f / (float)(a_ - t0_); t0_ = a_; f0_ = fr_; }
    if (!on_ || !def_vista) return;
    {   static const unsigned char seg[10] = { 0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F };
        int v = (int)(fps_ * 10.f + 0.5f), dig[4], nd = 0, i, k, x = (fw - fh * 4 / 3) / 2 + 12, S = 3, W = 4 * S, H = 7 * S, y0 = fh - 24 - 2 * H - S;
        VkRenderingAttachmentInfo ca; VkRenderingInfo ri; VkClearAttachment cl; VkClearRect cr;
        if (v > 9999) v = 9999;
        dig[nd++] = v % 10; v /= 10; dig[nd++] = v % 10; v /= 10; while (v) { dig[nd++] = v % 10; v /= 10; }
        memset(&ca, 0, sizeof ca); ca.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO; ca.imageView = def_vista; ca.imageLayout = VK_IMAGE_LAYOUT_GENERAL; ca.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD; ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        memset(&ri, 0, sizeof ri); ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO; ri.renderArea.extent.width = (uint32_t)fw; ri.renderArea.extent.height = (uint32_t)fh; ri.layerCount = 1; ri.colorAttachmentCount = 1; ri.pColorAttachments = &ca;
        vkCmdBeginRendering(cb[slot], &ri);
        memset(&cl, 0, sizeof cl); cl.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; cr.baseArrayLayer = 0; cr.layerCount = 1;
#define VKRECT(X, Y, WW, HH) do { cr.rect.offset.x = (X); cr.rect.offset.y = (Y); cr.rect.extent.width = (uint32_t)(WW); cr.rect.extent.height = (uint32_t)(HH); vkCmdClearAttachments(cb[slot], 1, &cl, 1, &cr); } while (0)
        cl.clearValue.color.float32[0] = 0.f; cl.clearValue.color.float32[1] = 0.f; cl.clearValue.color.float32[2] = 0.f; cl.clearValue.color.float32[3] = 1.f;
        VKRECT(x - 4, y0 - 4, (W + 2 * S) * nd + 3 * S + 8, 2 * H + S + 8);
        cl.clearValue.color.float32[0] = 1.f; cl.clearValue.color.float32[1] = 0.85f; cl.clearValue.color.float32[2] = 0.f;
        for (i = nd - 1; i >= 0; i--) {
            unsigned m = seg[dig[i]];
            int r[7][4] = { { x, y0 + 2 * H, W + 2 * S, S }, { x + W + S, y0 + H + S, S, H }, { x + W + S, y0 + S, S, H }, { x, y0, W + 2 * S, S },
                            { x, y0 + S, S, H }, { x, y0 + H + S, S, H }, { x, y0 + H, W + 2 * S, S } };
            for (k = 0; k < 7; k++) if (m >> k & 1u) VKRECT(r[k][0], r[k][1], r[k][2], r[k][3]);
            x += W + 3 * S;
            if (i == 1) { VKRECT(x - S, y0, S, S); x += S; }
        }
#undef VKRECT
        vkCmdEndRendering(cb[slot]); barrera_total(); }
}
void vk_vglSwapBuffers(GLboolean x)
{
    uint32_t im = 0; VkResult r; (void)x;
    if (!vk_ok) return;
    { extern void r36s_eventos(void); r36s_eventos(); }      /* pad and SDL events, once a frame (as the GLES vglSwapBuffers does) */
    empezar_cb(); cerrar_pase();
    vk_hud_fps();
    { double t0_ = ahora_ms(); r = vkAcquireNextImageKHR(dev, sc, UINT64_MAX, sem_img[slot], VK_NULL_HANDLE, &im); dg_adq_ms += ahora_ms() - t0_; }
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) { static unsigned av; if (av++ < 5) boot_log("VKGL: vkAcquireNextImageKHR %d", r); im = 0xFFFFFFFFu; }
    if (im != 0xFFFFFFFFu) {
        VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, sc_img[im], { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        VkClearColorValue negro = { { 0.f, 0.f, 0.f, 1.f } }; VkImageSubresourceRange rr = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }; VkImageBlit bl;
        float ancho = (float)fh * 4.f / 3.f, u0 = 0.5f - ancho / (2.f * (float)fw), ax, ay; const char *e = getenv("B3_PANTALLA");
        if (e && !strcmp(e, "llena")) u0 = 0.f;
        vkCmdPipelineBarrier(cb[slot], VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
        {   float asp_p = (float)sc_w / (float)sc_h, asp_i = (1.f - 2.f * u0) * (float)fw / (float)fh;
            if (asp_p > asp_i) { ax = asp_i / asp_p; ay = 1.f; } else { ax = 1.f; ay = asp_p / asp_i; } }
        if (ax < 0.999f || ay < 0.999f) vkCmdClearColorImage(cb[slot], sc_img[im], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &negro, 1, &rr);      /* (11-dic) bars only when the picture does not cover the screen */
        memset(&bl, 0, sizeof bl);
        bl.srcSubresource.aspectMask = bl.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; bl.srcSubresource.layerCount = bl.dstSubresource.layerCount = 1;
        bl.srcOffsets[0].x = (int32_t)(u0 * (float)fw + .5f); bl.srcOffsets[0].y = fh; bl.srcOffsets[1].x = (int32_t)((1.f - u0) * (float)fw + .5f); bl.srcOffsets[1].y = 0; bl.srcOffsets[1].z = 1;      /* flipped: GL row 0 is the bottom */
        bl.dstOffsets[0].x = (int32_t)((1.f - ax) * (float)sc_w / 2.f); bl.dstOffsets[0].y = (int32_t)((1.f - ay) * (float)sc_h / 2.f);
        bl.dstOffsets[1].x = (int32_t)((1.f + ax) * (float)sc_w / 2.f); bl.dstOffsets[1].y = (int32_t)((1.f + ay) * (float)sc_h / 2.f); bl.dstOffsets[1].z = 1;
        vkCmdBlitImage(cb[slot], def_img, VK_IMAGE_LAYOUT_GENERAL, sc_img[im], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_LINEAR);
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = 0; b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        vkCmdPipelineBarrier(cb[slot], VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    }
    {   /* B3_SHOT=<n>: every n frames the 4:3 game area, 640x480, to /tmp/b3_shot.ppm (as the GLES presenter does) */
        static int cada = -1; static unsigned nf; static uint32_t o_shot = 0xFFFFFFFFu;
        if (cada < 0) { const char *e = getenv("B3_SHOT"); cada = e ? atoi(e) : 0; }
        o_shot = 0xFFFFFFFFu;
        if (cada > 0 && ++nf % (unsigned)cada == 0) {
            VkBufferImageCopy c; o_shot = ring_alloc((uint32_t)fw * (uint32_t)fh * 4u, 16);
            memset(&c, 0, sizeof c); c.bufferOffset = o_shot; c.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; c.imageSubresource.layerCount = 1; c.imageExtent.width = (uint32_t)fw; c.imageExtent.height = (uint32_t)fh; c.imageExtent.depth = 1;
            vkCmdCopyImageToBuffer(cb[slot], def_img, VK_IMAGE_LAYOUT_GENERAL, ring[slot].b, 1, &c); barrera_total();
            vkEndCommandBuffer(cb[slot]); grabando = 0;
            {   VkPipelineStageFlags ws = VK_PIPELINE_STAGE_TRANSFER_BIT;
                VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, im != 0xFFFFFFFFu ? 1u : 0u, &sem_img[slot], &ws, 1, &cb[slot], im != 0xFFFFFFFFu ? 1u : 0u, &sem_fin[slot] };
                vkResetFences(dev, 1, &valla[slot]); vkQueueSubmit(cola, 1, &si, valla[slot]); vkWaitForFences(dev, 1, &valla[slot], VK_TRUE, UINT64_MAX); }
            {   static uint8_t rgb[640 * 480 * 3]; int x, y; float ancho = (float)fh * 4.f / 3.f, x0 = ((float)fw - ancho) / 2.f; FILE *fo;
                for (y = 0; y < 480; y++) { int sy = fh - 1 - (int)((float)y * (float)fh / 480.f); const uint8_t *fila = ring[slot].p + o_shot + (size_t)sy * (size_t)fw * 4u;
                    for (x = 0; x < 640; x++) { int sx = (int)(x0 + (float)x * ancho / 640.f); const uint8_t *px = fila + (size_t)sx * 4u; uint8_t *d = rgb + ((size_t)y * 640 + (size_t)x) * 3u; d[0] = px[0]; d[1] = px[1]; d[2] = px[2]; } }
                fo = fopen("/tmp/b3_shot.tmp", "wb"); if (fo) { fprintf(fo, "P6\n640 480\n255\n"); fwrite(rgb, 1, sizeof rgb, fo); fclose(fo); rename("/tmp/b3_shot.tmp", "/tmp/b3_shot.ppm"); } }
            if (im != 0xFFFFFFFFu) { VkPresentInfoKHR pi = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, NULL, 1, &sem_fin[slot], 1, &sc, &im, NULL }; vkQueuePresentKHR(cola, &pi); }
            goto siguiente;
        }
    }
    vkEndCommandBuffer(cb[slot]); grabando = 0;
    {   VkPipelineStageFlags ws = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, im != 0xFFFFFFFFu ? 1u : 0u, &sem_img[slot], &ws, 1, &cb[slot], im != 0xFFFFFFFFu ? 1u : 0u, &sem_fin[slot] };
        vkResetFences(dev, 1, &valla[slot]); vkQueueSubmit(cola, 1, &si, valla[slot]); }
    if (im != 0xFFFFFFFFu) { VkPresentInfoKHR pi = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, NULL, 1, &sem_fin[slot], 1, &sc, &im, NULL }; double t0_; extern void vgl_tope_antes(void); extern void vgl_tope_despues(void); vgl_tope_antes(); t0_ = ahora_ms(); vkQueuePresentKHR(cola, &pi); dg_pres_ms += ahora_ms() - t0_; vgl_tope_despues(); }      /* (11-dic) 30 fps lock as on GLES */
    /* next slot: its previous frame must be finished before its ring and garbage are reused */
siguiente:
    slot = (slot + 1) % NSLOT; vk_fr++;
    { double t0_ = ahora_ms(); vkWaitForFences(dev, 1, &valla[slot], VK_TRUE, UINT64_MAX); dg_espera_ms += ahora_ms() - t0_; }
    vaciar_basura(slot); ring[slot].pos = 0;
    empezar_cb();
    {   static unsigned n_; static double t0_; struct timespec ts; double a_; clock_gettime(CLOCK_MONOTONIC, &ts); a_ = ts.tv_sec + ts.tv_nsec / 1e9; n_++;
        if (!t0_) t0_ = a_; if (a_ - t0_ >= 5.0) { boot_log("VKGL/5s: %u fotogramas (%.1f fps), %u pipelines | ms/fot: dibujos %.1f adquirir %.1f presentar %.1f | espera GPU %.1f ms/fot, pases %.1f/fot, cortes por subida %.1f/fot | dibujos %u sin_programa %u sin_destino %u sin_pipeline %u recorte_vacio %u | enlazados %u mal %u | texturas %u | fb %u", n_, n_ / (a_ - t0_), npipes, dg_dib_ms / (n_ ? n_ : 1), dg_adq_ms / (n_ ? n_ : 1), dg_pres_ms / (n_ ? n_ : 1), dg_espera_ms / (n_ ? n_ : 1), (double)dg_pases / (n_ ? n_ : 1), (double)dg_cortes_subida / (n_ ? n_ : 1), dg_dib, dg_noprog, dg_nopase, dg_nopipe, dg_vacio, dg_link_ok, dg_link_mal, dg_tex, E.fb); dg_dib = dg_noprog = dg_nopase = dg_nopipe = dg_vacio = 0; dg_pases = dg_cortes_subida = 0; dg_espera_ms = dg_adq_ms = dg_pres_ms = dg_dib_ms = 0; n_ = 0; t0_ = a_; } }
}
void vk_vglWaitVblankStart(GLboolean b) { (void)b; }
void vk_vglUseTripleBuffering(GLboolean b) { (void)b; }
void vk_vglSetupGarbageCollector(int a, int b) { (void)a; (void)b; }

/* ---------------------------------------------------------------- start-up */
static int iniciar_vulkan(void)
{
    const char *rutas[] = { "./vulkan/libvulkan_malisx2.so", "../vulkan/libvulkan_malisx2.so", "libvulkan_malisx2.so" }; void *h = NULL; int i; uint32_t n;
    const char *ruta_env = getenv("B3_VK_DRIVER");
    if (ruta_env) h = dlopen(ruta_env, RTLD_NOW | RTLD_LOCAL);
    for (i = 0; !h && i < 3; i++) h = dlopen(rutas[i], RTLD_NOW | RTLD_LOCAL);
    if (!h) { boot_log("VKGL: no se encontró libvulkan_malisx2.so (%s)", dlerror()); return 0; }
    gipa = (PFN_vkGetInstanceProcAddr)dlsym(h, "vk_icdGetInstanceProcAddr");
    {   typedef VkResult (*neg_t)(uint32_t *); neg_t neg = (neg_t)dlsym(h, "vk_icdNegotiateLoaderICDInterfaceVersion"); if (neg) { uint32_t v = 5; neg(&v); } }
    if (!gipa) { boot_log("VKGL: el controlador no exporta vk_icdGetInstanceProcAddr"); return 0; }
    p_vkCreateInstance = (PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance");
    {   const char *ie[] = { "VK_KHR_surface", "VK_KHR_display" };
        VkApplicationInfo ai = { VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "Burnout 3", 1, "b3", 1, VK_API_VERSION_1_1 };
        VkInstanceCreateInfo ic = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &ai, 0, NULL, 2, ie };
        if (p_vkCreateInstance(&ic, NULL, &inst) != VK_SUCCESS) { boot_log("VKGL: vkCreateInstance falló"); return 0; } }
#define VK_LI(f) f = (PFN_##f)gipa(inst, #f);
    VKF_INST(VK_LI)
    n = 1; vkEnumeratePhysicalDevices(inst, &n, &pd); if (!n) { boot_log("VKGL: sin GPU"); return 0; }
    vkGetPhysicalDeviceMemoryProperties(pd, &memp);
    {   VkPhysicalDeviceProperties pp; vkGetPhysicalDeviceProperties(pd, &pp); boot_log("VKGL: %s, Vulkan %u.%u.%u", pp.deviceName, VK_VERSION_MAJOR(pp.apiVersion), VK_VERSION_MINOR(pp.apiVersion), VK_VERSION_PATCH(pp.apiVersion)); }
    /* display surface: the first display, its 640x480 (or first) mode, the first plane that drives it */
    {   VkDisplayPropertiesKHR dp; VkDisplayModePropertiesKHR mp[16]; VkDisplayPlanePropertiesKHR pl[8]; uint32_t nm = 16, np = 8, k, plano = 0, m_ = 0; VkDisplaySurfaceCreateInfoKHR si;
        n = 1; if (vkGetPhysicalDeviceDisplayPropertiesKHR(pd, &n, &dp) < 0 || !n) { boot_log("VKGL: sin pantalla (VK_KHR_display)"); return 0; }
        vkGetDisplayModePropertiesKHR(pd, dp.display, &nm, mp);
        for (k = 0; k < nm; k++) if (mp[k].parameters.visibleRegion.width == 640 && mp[k].parameters.visibleRegion.height == 480) { m_ = k; break; }
        vkGetPhysicalDeviceDisplayPlanePropertiesKHR(pd, &np, pl);
        for (k = 0; k < np; k++) { uint32_t nd = 4; VkDisplayKHR ds[4]; uint32_t j; vkGetDisplayPlaneSupportedDisplaysKHR(pd, k, &nd, ds); for (j = 0; j < nd; j++) if (ds[j] == dp.display) { plano = k; k = np; break; } }
        memset(&si, 0, sizeof si); si.sType = VK_STRUCTURE_TYPE_DISPLAY_SURFACE_CREATE_INFO_KHR; si.displayMode = mp[m_].displayMode; si.planeIndex = plano;
        si.transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR; si.alphaMode = VK_DISPLAY_PLANE_ALPHA_OPAQUE_BIT_KHR; si.imageExtent = mp[m_].parameters.visibleRegion;
        sc_w = si.imageExtent.width; sc_h = si.imageExtent.height;
        if (vkCreateDisplayPlaneSurfaceKHR(inst, &si, NULL, &sup) != VK_SUCCESS) { boot_log("VKGL: vkCreateDisplayPlaneSurfaceKHR falló"); return 0; }
        boot_log("VKGL: pantalla %ux%u @ %u mHz, plano %u", sc_w, sc_h, mp[m_].parameters.refreshRate, plano); }
    /* device: one graphics queue; push descriptors, dynamic rendering, extended dynamic state, 8-bit indices */
    {   VkQueueFamilyProperties qf[4]; uint32_t nq = 4; float pr = 1.f; VkDeviceQueueCreateInfo qi; VkDeviceCreateInfo di;
        const char *de[] = { "VK_KHR_swapchain", "VK_KHR_push_descriptor", "VK_KHR_dynamic_rendering", "VK_EXT_extended_dynamic_state", "VK_EXT_index_type_uint8" };
        VkPhysicalDeviceIndexTypeUint8FeaturesEXT u8 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_INDEX_TYPE_UINT8_FEATURES_EXT, NULL, VK_TRUE };
        VkPhysicalDeviceExtendedDynamicStateFeaturesEXT eds = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_FEATURES_EXT, &u8, VK_TRUE };
        VkPhysicalDeviceDynamicRenderingFeaturesKHR dr = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES_KHR, &eds, VK_TRUE };
        vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, qf);
        for (qfam = 0; qfam < nq && !(qf[qfam].queueFlags & VK_QUEUE_GRAPHICS_BIT); qfam++) ;
        memset(&qi, 0, sizeof qi); qi.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO; qi.queueFamilyIndex = qfam; qi.queueCount = 1; qi.pQueuePriorities = &pr;
        memset(&di, 0, sizeof di); di.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO; di.pNext = &dr; di.queueCreateInfoCount = 1; di.pQueueCreateInfos = &qi; di.enabledExtensionCount = 5; di.ppEnabledExtensionNames = de;
        if (vkCreateDevice(pd, &di, NULL, &dev) != VK_SUCCESS) { boot_log("VKGL: vkCreateDevice falló"); return 0; } }
#define VK_LD(f) f = (PFN_##f)vkGetDeviceProcAddr(dev, #f); if (!f) f = (PFN_##f)vkGetDeviceProcAddr(dev, #f "KHR"); if (!f) f = (PFN_##f)vkGetDeviceProcAddr(dev, #f "EXT");
    VKF_DEV(VK_LD)
    if (!vkCmdBeginRendering || !vkCmdPushDescriptorSetKHR || !vkCmdSetCullMode) { boot_log("VKGL: faltan funciones (rendering %p, push %p, eds %p)", (void *)vkCmdBeginRendering, (void *)vkCmdPushDescriptorSetKHR, (void *)vkCmdSetCullMode); return 0; }
    vkGetDeviceQueue(dev, qfam, 0, &cola);
    /* swapchain */
    {   VkSurfaceCapabilitiesKHR cap; VkSurfaceFormatKHR sf[16]; uint32_t nf = 16, k; VkSwapchainCreateInfoKHR ci; VkBool32 ok = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(pd, qfam, sup, &ok);
        vkGetPhysicalDeviceSurfaceCapabilitiesKHR(pd, sup, &cap); vkGetPhysicalDeviceSurfaceFormatsKHR(pd, sup, &nf, sf);
        sc_fmt = sf[0].format; for (k = 0; k < nf; k++) if (sf[k].format == VK_FORMAT_B8G8R8A8_UNORM) sc_fmt = sf[k].format;
        memset(&ci, 0, sizeof ci); ci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR; ci.surface = sup; ci.minImageCount = cap.minImageCount < 3 ? 3 : cap.minImageCount;      /* 3: acquire does not wait for the previous flip */
        { const char *e_ = getenv("B3_VK_IMAGENES"); if (e_) ci.minImageCount = (uint32_t)atoi(e_); }
        if (cap.maxImageCount && ci.minImageCount > cap.maxImageCount) ci.minImageCount = cap.maxImageCount;
        ci.imageFormat = sc_fmt; ci.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR; ci.imageExtent.width = sc_w; ci.imageExtent.height = sc_h; ci.imageArrayLayers = 1;
        ci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT; ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE; ci.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
        ci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR; ci.presentMode = getenv("B3_SIN_VSYNC") ? VK_PRESENT_MODE_IMMEDIATE_KHR : VK_PRESENT_MODE_FIFO_KHR; ci.clipped = VK_TRUE;
        if (vkCreateSwapchainKHR(dev, &ci, NULL, &sc) != VK_SUCCESS) { ci.presentMode = VK_PRESENT_MODE_FIFO_KHR; if (vkCreateSwapchainKHR(dev, &ci, NULL, &sc) != VK_SUCCESS) { boot_log("VKGL: sin swapchain"); return 0; } }
        sc_n = 4; vkGetSwapchainImagesKHR(dev, sc, &sc_n, sc_img);
        {   uint32_t npm = 8; VkPresentModeKHR pm[8]; PFN_vkGetPhysicalDeviceSurfacePresentModesKHR f_ = (PFN_vkGetPhysicalDeviceSurfacePresentModesKHR)gipa(inst, "vkGetPhysicalDeviceSurfacePresentModesKHR"); char b_[64] = ""; uint32_t k_;
            if (f_) { f_(pd, sup, &npm, pm); for (k_ = 0; k_ < npm; k_++) { char t_[8]; snprintf(t_, sizeof t_, " %d", (int)pm[k_]); strcat(b_, t_); } }
            boot_log("VKGL: modos de presentación:%s (pedido %d), imágenes mín %u máx %u", b_, (int)ci.presentMode, cap.minImageCount, cap.maxImageCount); }
        boot_log("VKGL: swapchain %u imágenes, formato %d, ok=%u", sc_n, (int)sc_fmt, ok); }
    /* commands, sync, rings */
    {   VkCommandPoolCreateInfo pi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, qfam };
        VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, VK_NULL_HANDLE, VK_COMMAND_BUFFER_LEVEL_PRIMARY, NSLOT };
        VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, NULL, VK_FENCE_CREATE_SIGNALED_BIT }; VkSemaphoreCreateInfo si = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, NULL, 0 };
        VkPipelineCacheCreateInfo ci = { VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO, NULL, 0, 0, NULL }; int s;
        vkCreateCommandPool(dev, &pi, NULL, &pool); ai.commandPool = pool; vkAllocateCommandBuffers(dev, &ai, cb);
        for (s = 0; s < NSLOT; s++) { vkCreateFence(dev, &fi, NULL, &valla[s]); vkCreateSemaphore(dev, &si, NULL, &sem_img[s]); vkCreateSemaphore(dev, &si, NULL, &sem_fin[s]);
            ring[s].tam = RING_TAM; if (!crear_buffer(RING_TAM, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, &ring[s].b, &ring[s].m, &ring[s].p)) { boot_log("VKGL: sin anillo"); return 0; } }
        vkCreatePipelineCache(dev, &ci, NULL, &pcache); }
    vk_ok = 1;
    return 1;
}
GLboolean vk_vglInitWithCustomSizes(int a, int w, int h, int c, int d, int e, int f, int g)
{
    extern int r36s_sdl_iniciar_sin_video(void); (void)a; (void)c; (void)d; (void)e; (void)f; (void)g;
    r36s_sdl_iniciar_sin_video();
    fw = w; fh = h;
    E.bs = GL_ONE; E.bd = GL_ZERO; E.be = GL_FUNC_ADD; E.df = GL_LESS; E.dmask = 1; E.cf = GL_BACK; E.ff = GL_CCW; E.vp[2] = w; E.vp[3] = h;
    m_id(E.pila[0][0]); m_id(E.pila[1][0]);
    if (!iniciar_vulkan()) { boot_log("VKGL: Vulkan no arrancó"); return GL_FALSE; }
    empezar_cb();
    crear_imagen(fw, fh, VK_FORMAT_R8G8B8A8_UNORM, 0, &def_img, &def_mem, &def_vista);
    if (getenv("B3_VK_D24")) vk_fmt_prof = VK_FORMAT_X8_D24_UNORM_PACK32;
    crear_imagen(fw, fh, vk_fmt_prof, 1, &def_prof_img, &def_prof_mem, &def_prof_vista);
    boot_log("VKGL: listo, búfer de pantalla %dx%d", fw, fh);
    return GL_TRUE;
}
int vk_activo(void) { static int v = -1; if (v < 0) { const char *e = getenv("B3_VULKAN"); v = e && e[0] == '1'; } return v; }
