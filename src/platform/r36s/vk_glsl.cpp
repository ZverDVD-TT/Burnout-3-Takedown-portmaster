/* vk_glsl.cpp — R36S Vulkan backend: GLSL (OpenGL style, loose uniforms) -> SPIR-V with glslang's relaxed Vulkan rules.
 * Loose uniforms of both stages are gathered into one uniform block (set 0, binding 0); samplers get bindings from 1 on.
 * Returns the SPIR-V of both stages and a reflection of the block (name, offset, array size and stride) and of the samplers. */
#include <glslang/Public/ShaderLang.h>
#include <glslang/Public/ResourceLimits.h>
#include <glslang/SPIRV/GlslangToSpv.h>
#include <glslang/Include/Types.h>      /* complete TType (from the glslang sources: B3_GLSLANG_SRC) */
#include <string.h>
#include <stdlib.h>
#include <string>
#include <vector>
#include "vk_glsl.h"

static int vkg_iniciado;

static void copiar_log(vkg_out *o, const char *a, const char *b)
{
    snprintf(o->log, sizeof o->log, "%s%s%s", a ? a : "", (a && b && *a && *b) ? " | " : "", b ? b : "");
}

extern "C" int vkg_compilar(const char *vs, const char *fs, vkg_out *o)
{
    memset(o, 0, sizeof *o);
    if (!vkg_iniciado) { glslang::InitializeProcess(); vkg_iniciado = 1; }
    glslang::TShader sv(EShLangVertex), sf(EShLangFragment);
    glslang::TShader *st[2] = { &sv, &sf };
    const char *src[2] = { vs, fs };
    for (int i = 0; i < 2; i++) {
        glslang::TShader *s = st[i];
        s->setStrings(&src[i], 1);
        s->setEnvInput(glslang::EShSourceGlsl, i ? EShLangFragment : EShLangVertex, glslang::EShClientVulkan, 100);
        s->setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_1);
        s->setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_3);
        s->setEnvInputVulkanRulesRelaxed();
        s->setGlobalUniformBlockName("b3_U");
        s->setGlobalUniformSet(0);
        s->setGlobalUniformBinding(0);
        s->setAutoMapBindings(true);
        s->setAutoMapLocations(true);
        s->setShiftBinding(glslang::EResTexture, 1);
        s->setShiftBinding(glslang::EResSampler, 1);
        if (!s->parse(GetDefaultResources(), 450, false, (EShMessages)(EShMsgSpvRules | EShMsgVulkanRules))) {
            copiar_log(o, i ? "FS" : "VS", s->getInfoLog()); return 0; }
    }
    glslang::TProgram p;
    p.addShader(&sv); p.addShader(&sf);
    if (!p.link((EShMessages)(EShMsgSpvRules | EShMsgVulkanRules))) { copiar_log(o, "link", p.getInfoLog()); return 0; }
    if (!p.mapIO()) { copiar_log(o, "mapIO", p.getInfoLog()); return 0; }
    p.buildReflection(EShReflectionDefault | EShReflectionSeparateBuffers | EShReflectionAllBlockVariables);
    for (int i = 0; i < p.getNumUniformBlocks(); i++) {
        const glslang::TObjectReflection &b = p.getUniformBlock(i);
        if (b.size > o->ubo_tam) o->ubo_tam = b.size;
    }
    for (int i = 0; i < p.getNumUniformVariables() && o->nuni < VKG_MAX_UNI; i++) {
        const glslang::TObjectReflection &u = p.getUniform(i);
        vkg_uni *d = &o->uni[o->nuni];
        std::string n = u.name; size_t br = n.find('['); if (br != std::string::npos) n = n.substr(0, br);
        size_t pt = n.rfind('.'); if (pt != std::string::npos) n = n.substr(pt + 1);      /* "b3_U.K" -> "K" */
        strncpy(d->nombre, n.c_str(), sizeof d->nombre - 1);
        const glslang::TType *ty = u.getType();
        d->muestreador = (ty && ty->getBasicType() == glslang::EbtSampler) || (u.glDefineType >= 0x8B5D && u.glDefineType <= 0x8B64);      /* GL_SAMPLER_1D..2D_SHADOW */
        d->binding = d->muestreador ? u.getBinding() : -1;
        d->desp = d->muestreador ? 0 : u.offset;
        d->n = u.size > 0 ? u.size : 1;
        d->paso = u.arrayStride > 0 ? u.arrayStride : 16;
        o->nuni++;
    }
    std::vector<unsigned int> spv[2];
    glslang::SpvOptions op; op.generateDebugInfo = false; op.disableOptimizer = true; op.validate = false;
    glslang::GlslangToSpv(*p.getIntermediate(EShLangVertex), spv[0], &op);
    glslang::GlslangToSpv(*p.getIntermediate(EShLangFragment), spv[1], &op);
    o->nvs = spv[0].size() * 4; o->nfs = spv[1].size() * 4;
    o->vs = (uint32_t *)malloc(o->nvs); o->fs = (uint32_t *)malloc(o->nfs);
    memcpy(o->vs, spv[0].data(), o->nvs); memcpy(o->fs, spv[1].data(), o->nfs);
    return 1;
}

extern "C" void vkg_liberar(vkg_out *o) { free(o->vs); free(o->fs); o->vs = o->fs = 0; }
