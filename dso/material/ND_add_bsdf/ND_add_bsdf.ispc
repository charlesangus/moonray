// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_add_bsdf.ispc

#include "attributes.isph"

#include <moonray/rendering/shading/ispc/EvalShader.isph>
#include <moonray/rendering/shading/ispc/MaterialApi.isph>

struct ND_add_bsdf
{
    uniform intptr_t mIn1;
    uniform intptr_t mIn2;
};

export const uniform ND_add_bsdf * uniform
ND_add_bsdf_get(const uniform Material * uniform material)
{
    return MATERIAL_GET_ISPC_CPTR(ND_add_bsdf, material);
}

static void
shade(const uniform Material *      uniform  me,
            uniform ShadingTLState *uniform  tls,
      const varying State                   &state,
            varying BsdfBuilder             &bsdfBuilder)
{
    const uniform ND_add_bsdf * uniform data = ND_add_bsdf_get(me);
    const uniform Material * uniform in1 = (const uniform Material * uniform) data->mIn1;
    const uniform Material * uniform in2 = (const uniform Material * uniform) data->mIn2;
    if (in1 == NULL && in2 == NULL) {
        return;
    }

    const varying Color one = Color_ctor(1.f);
    const varying bool open1 = BsdfBuilder_startBranch(bsdfBuilder, one);
    if (in1 != NULL) {
        if (open1) {
            shadeMaterial(in1, tls, 1, &state, &bsdfBuilder);
        }
    }
    const varying bool open2 = BsdfBuilder_nextBranch(bsdfBuilder, one);
    if (in2 != NULL) {
        if (open2) {
            shadeMaterial(in2, tls, 1, &state, &bsdfBuilder);
        }
    }
    BsdfBuilder_endBranches(bsdfBuilder);
}

DEFINE_MATERIAL_SHADER(ND_add_bsdf, shade)
