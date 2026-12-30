// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_surface.ispc

#include "attributes.isph"

#include <moonray/rendering/shading/ispc/EvalShader.isph>
#include <moonray/rendering/shading/ispc/MaterialApi.isph>

struct ND_surface
{
    uniform intptr_t mBsdf;
};

export const uniform ND_surface * uniform
ND_surface_get(const uniform Material * uniform material)
{
    return MATERIAL_GET_ISPC_CPTR(ND_surface, material);
}

static void
shade(const uniform Material *      uniform  me,
            uniform ShadingTLState *uniform  tls,
      const varying State                   &state,
            varying BsdfBuilder             &bsdfBuilder)
{
    const uniform ND_surface * uniform data = ND_surface_get(me);
    const uniform Material * uniform bsdf = (const uniform Material * uniform) data->mBsdf;

    if (getAttrThinWalled(me)) {
        BsdfBuilder_setThinGeo(bsdfBuilder);
    }

    const varying Color edf = evalAttrEdf(me, tls, state);
    const varying bool emits = !isBlack(edf);
    if (bsdf == NULL && !any(emits)) {
        return;
    }

    const varying Color one = Color_ctor(1.f);
    const varying bool open = BsdfBuilder_startBranch(bsdfBuilder, one);
    if (open) {
        if (bsdf != NULL) {
            shadeMaterial(bsdf, tls, 1, &state, &bsdfBuilder);
        }
        if (emits) {
            BsdfBuilder_addEmission(bsdfBuilder, edf);
        }
    }
    BsdfBuilder_endBranches(bsdfBuilder);
}

DEFINE_MATERIAL_SHADER(ND_surface, shade)
