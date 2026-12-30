// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_subsurface_bsdf.ispc

#include "attributes.isph"
#include "labels.isph"

#include <moonray/rendering/shading/ispc/MaterialApi.isph>

struct ND_subsurface_bsdf
{
    uniform intptr_t mNormalMap;
    uniform intptr_t mSampleNormalFunc;
    uniform intptr_t mEvalSubsurfaceNormal;
};

export const uniform ND_subsurface_bsdf * uniform
ND_subsurface_bsdf_get(const uniform Material * uniform material)
{
    return MATERIAL_GET_ISPC_CPTR(ND_subsurface_bsdf, material);
}

static void
shade(const uniform Material *      uniform  me,
            uniform ShadingTLState *uniform  tls,
      const varying State                   &state,
            varying BsdfBuilder             &bsdfBuilder)
{
    const uniform ND_subsurface_bsdf * uniform data = ND_subsurface_bsdf_get(me);

    const varying float weight = saturate(evalAttrWeight(me, tls, state));
    const varying Color color = evalAttrColor(me, tls, state);
    const varying Color radius = evalAttrRadius(me, tls, state);
    const varying Vec3f N = evalNormal(me, tls, state,
                                       (const uniform NormalMap * uniform) data->mNormalMap,
                                       (uniform SampleNormalPtr) data->mSampleNormalFunc,
                                       1.f, NULL, NULL);

    // The integrator calls the C++ normal function at exit points even for
    // vector shading, so the BSSRDF takes the same one as the scalar path.
    varying NormalizedDiffusion diffusion;
    NormalizedDiffusion_init(diffusion, N, color, radius, me, NULL, data->mEvalSubsurfaceNormal);
    BsdfBuilder_addNormalizedDiffusion(bsdfBuilder, diffusion, weight, BSDFBUILDER_PHYSICAL,
                                       aovDiffuse);
}

DEFINE_MATERIAL_SHADER(ND_subsurface_bsdf, shade)
