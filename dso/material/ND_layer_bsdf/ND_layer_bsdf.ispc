// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_layer_bsdf.ispc

#include "attributes.isph"

#include <moonray/rendering/shading/ispc/EvalShader.isph>
#include <moonray/rendering/shading/ispc/MaterialApi.isph>

struct ND_layer_bsdf
{
    uniform intptr_t mTop;
    uniform intptr_t mBase;
};

export const uniform ND_layer_bsdf * uniform
ND_layer_bsdf_get(const uniform Material * uniform material)
{
    return MATERIAL_GET_ISPC_CPTR(ND_layer_bsdf, material);
}

static void
shade(const uniform Material *      uniform  me,
            uniform ShadingTLState *uniform  tls,
      const varying State                   &state,
            varying BsdfBuilder             &bsdfBuilder)
{
    const uniform ND_layer_bsdf * uniform data = ND_layer_bsdf_get(me);
    const uniform Material * uniform top = (const uniform Material * uniform) data->mTop;
    const uniform Material * uniform base = (const uniform Material * uniform) data->mBase;
    if (top == NULL && base == NULL) {
        return;
    }

    // The branch keeps the top's attenuation from reaching lobes that a
    // parent adds after this layer; the parent sees the pair's transmittance.
    const varying Color one = Color_ctor(1.f);
    const varying bool open = BsdfBuilder_startBranch(bsdfBuilder, one);
    if (open) {
        if (top != NULL) {
            shadeMaterial(top, tls, 1, &state, &bsdfBuilder);
        }
        if (base != NULL) {
            shadeMaterial(base, tls, 1, &state, &bsdfBuilder);
        }
    }
    BsdfBuilder_endBranches(bsdfBuilder);
}

DEFINE_MATERIAL_SHADER(ND_layer_bsdf, shade)
