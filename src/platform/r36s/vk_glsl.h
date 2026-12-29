/* vk_glsl.h — GLSL -> SPIR-V for the R36S Vulkan backend (vk_glsl.cpp, glslang). */
#ifndef VK_GLSL_H
#define VK_GLSL_H
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
#define VKG_MAX_UNI 64
typedef struct { char nombre[32]; int muestreador, binding, desp, n, paso; } vkg_uni;      /* sampler: binding; value: offset in the block, array size, stride */
typedef struct { uint32_t *vs, *fs; size_t nvs, nfs; int ubo_tam, nuni; vkg_uni uni[VKG_MAX_UNI]; char log[1024]; } vkg_out;
int vkg_compilar(const char *vs, const char *fs, vkg_out *o);      /* GLSL 450 (loose uniforms allowed) of both stages */
void vkg_liberar(vkg_out *o);
#ifdef __cplusplus
}
#endif
#endif
