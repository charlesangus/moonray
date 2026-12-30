// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_multiply_bsdfF.ispc

#include "attributes.isph"

#include <moonray/rendering/shading/ispc/EvalShader.isph>
#include <moonray/rendering/shading/ispc/MaterialApi.isph>

struct ND_multiply_bsdfF
{
    uniform intptr_t mIn1;
};

export const uniform ND_multiply_bsdfF * uniform
ND_multiply_bsdfF_get(const uniform Material * uniform material)
{
    return MATERIAL_GET_ISPC_CPTR(ND_multiply_bsdfF, material);
}

static void
shade(const uniform Material *      uniform  me,
            uniform ShadingTLState *uniform  tls,
      const varying State                   &state,
            varying BsdfBuilder             &bsdfBuilder)
{
    const uniform ND_multiply_bsdfF * uniform data = ND_multiply_bsdfF_get(me);
    const uniform Material * uniform in1 = (const uniform Material * uniform) data->mIn1;
    if (in1 == NULL) {
        return;
    }

    const varying float weight = saturate(evalAttrIn2(me, tls, state));
    const varying bool open = BsdfBuilder_startBranch(bsdfBuilder, Color_ctor(weight));
    if (open) {
        shadeMaterial(in1, tls, 1, &state, &bsdfBuilder);
    }
    BsdfBuilder_endBranches(bsdfBuilder);
}

DEFINE_MATERIAL_SHADER(ND_multiply_bsdfF, shade)
