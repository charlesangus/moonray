// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_mix_surfaceshader.ispc

#include "attributes.isph"

#include <moonray/rendering/shading/ispc/EvalShader.isph>
#include <moonray/rendering/shading/ispc/MaterialApi.isph>

struct ND_mix_surfaceshader
{
    uniform intptr_t mFg;
    uniform intptr_t mBg;
};

extern "C" void
ND_mix_surfaceshader_presencev(const uniform Material * uniform parent,
                               const uniform Material * uniform child,
                               uniform ShadingTLState * uniform tls,
                               const varying State * uniform state,
                               uniform int laneMask,
                               varying float * uniform result);

export const uniform ND_mix_surfaceshader * uniform
ND_mix_surfaceshader_get(const uniform Material * uniform material)
{
    return MATERIAL_GET_ISPC_CPTR(ND_mix_surfaceshader, material);
}

// MaterialX's unconnected surfaceshader is black and opaque, so a missing
// side keeps its share of the mix and full presence but adds no lobes.
static varying float
childPresence(const uniform Material * uniform me,
              const uniform Material * uniform child,
              uniform ShadingTLState * uniform tls,
              const varying State &state)
{
    varying float result = 1.f;
    ND_mix_surfaceshader_presencev(me, child, tls, &state, (uniform int) lanemask(), &result);
    return result;
}

static void
shade(const uniform Material *      uniform  me,
            uniform ShadingTLState *uniform  tls,
      const varying State                   &state,
            varying BsdfBuilder             &bsdfBuilder)
{
    const uniform ND_mix_surfaceshader * uniform data = ND_mix_surfaceshader_get(me);
    const uniform Material * uniform fg = (const uniform Material * uniform) data->mFg;
    const uniform Material * uniform bg = (const uniform Material * uniform) data->mBg;
    if (fg == NULL && bg == NULL) {
        return;
    }

    // The renderer applies only this material's presence, so the lobes are
    // conditioned on a hit: each side is weighted by its share of presence.
    const varying float m = saturate(evalAttrMix(me, tls, state));
    const varying float bgShare = (1.f - m) * childPresence(me, bg, tls, state);
    const varying float fgShare = m * childPresence(me, fg, tls, state);
    const varying float total = bgShare + fgShare;
    const varying float invTotal = total > 0.f ? 1.f / total : 0.f;

    const varying bool bgOpen = BsdfBuilder_startBranch(bsdfBuilder, Color_ctor(bgShare * invTotal));
    if (bg != NULL) {
        if (bgOpen) {
            shadeMaterial(bg, tls, 1, &state, &bsdfBuilder);
        }
    }
    const varying bool fgOpen = BsdfBuilder_nextBranch(bsdfBuilder, Color_ctor(fgShare * invTotal));
    if (fg != NULL) {
        if (fgOpen) {
            shadeMaterial(fg, tls, 1, &state, &bsdfBuilder);
        }
    }
    BsdfBuilder_endBranches(bsdfBuilder);
}

DEFINE_MATERIAL_SHADER(ND_mix_surfaceshader, shade)
