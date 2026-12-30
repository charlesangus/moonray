// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_multiply_bsdfC.ispc

#include "attributes.isph"

#include <moonray/rendering/shading/ispc/EvalShader.isph>
#include <moonray/rendering/shading/ispc/MaterialApi.isph>

struct ND_multiply_bsdfC
{
    uniform intptr_t mIn1;
};

export const uniform ND_multiply_bsdfC * uniform
ND_multiply_bsdfC_get(const uniform Material * uniform material)
{
    return MATERIAL_GET_ISPC_CPTR(ND_multiply_bsdfC, material);
}

static void
shade(const uniform Material *      uniform  me,
            uniform ShadingTLState *uniform  tls,
      const varying State                   &state,
            varying BsdfBuilder             &bsdfBuilder)
{
    const uniform ND_multiply_bsdfC * uniform data = ND_multiply_bsdfC_get(me);
    const uniform Material * uniform in1 = (const uniform Material * uniform) data->mIn1;
    if (in1 == NULL) {
        return;
    }

    const varying Color weight = evalAttrIn2(me, tls, state);
    const varying Color clamped = Color_ctor(saturate(weight.r), saturate(weight.g), saturate(weight.b));
    const varying bool open = BsdfBuilder_startBranch(bsdfBuilder, clamped);
    if (open) {
        shadeMaterial(in1, tls, 1, &state, &bsdfBuilder);
    }
    BsdfBuilder_endBranches(bsdfBuilder);
}

DEFINE_MATERIAL_SHADER(ND_multiply_bsdfC, shade)
