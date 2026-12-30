// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_mix_bsdf.ispc

#include "attributes.isph"

#include <moonray/rendering/shading/ispc/EvalShader.isph>
#include <moonray/rendering/shading/ispc/MaterialApi.isph>

struct ND_mix_bsdf
{
    uniform intptr_t mFg;
    uniform intptr_t mBg;
};

export const uniform ND_mix_bsdf * uniform
ND_mix_bsdf_get(const uniform Material * uniform material)
{
    return MATERIAL_GET_ISPC_CPTR(ND_mix_bsdf, material);
}

static void
shade(const uniform Material *      uniform  me,
            uniform ShadingTLState *uniform  tls,
      const varying State                   &state,
            varying BsdfBuilder             &bsdfBuilder)
{
    const uniform ND_mix_bsdf * uniform data = ND_mix_bsdf_get(me);
    const uniform Material * uniform fg = (const uniform Material * uniform) data->mFg;
    const uniform Material * uniform bg = (const uniform Material * uniform) data->mBg;
    if (fg == NULL && bg == NULL) {
        return;
    }

    const varying float mix = saturate(evalAttrMix(me, tls, state));
    const varying bool bgOpen = BsdfBuilder_startBranch(bsdfBuilder, Color_ctor(1.f - mix));
    if (bg != NULL) {
        if (bgOpen) {
            shadeMaterial(bg, tls, 1, &state, &bsdfBuilder);
        }
    }
    const varying bool fgOpen = BsdfBuilder_nextBranch(bsdfBuilder, Color_ctor(mix));
    if (fg != NULL) {
        if (fgOpen) {
            shadeMaterial(fg, tls, 1, &state, &bsdfBuilder);
        }
    }
    BsdfBuilder_endBranches(bsdfBuilder);
}

DEFINE_MATERIAL_SHADER(ND_mix_bsdf, shade)
