// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_sheen_bsdf.ispc

#include "attributes.isph"
#include "labels.isph"

#include <moonray/rendering/shading/ispc/MaterialApi.isph>

struct ND_sheen_bsdf
{
    uniform intptr_t mNormalMap;
    uniform intptr_t mSampleNormalFunc;
};

export const uniform ND_sheen_bsdf * uniform
ND_sheen_bsdf_get(const uniform Material * uniform material)
{
    return MATERIAL_GET_ISPC_CPTR(ND_sheen_bsdf, material);
}

static void
shade(const uniform Material *      uniform  me,
            uniform ShadingTLState *uniform  tls,
      const varying State                   &state,
            varying BsdfBuilder             &bsdfBuilder)
{
    const uniform ND_sheen_bsdf * uniform data = ND_sheen_bsdf_get(me);

    const varying float weight = saturate(evalAttrWeight(me, tls, state));
    const varying Color color = evalAttrColor(me, tls, state);
    const varying float roughness = evalAttrRoughness(me, tls, state);
    const varying Vec3f N = evalNormal(me, tls, state,
                                       (const uniform NormalMap * uniform) data->mNormalMap,
                                       (uniform SampleNormalPtr) data->mSampleNormalFunc,
                                       1.f, NULL, NULL);

    // Absorbing fibers leave the colour out of the attenuation, so the layers
    // beneath see 1 - weight * albedo, as MaterialX's sheen throughput is.
    varying VelvetBRDF velvet;
    VelvetBRDF_init(velvet, N, roughness, color, true);
    BsdfBuilder_addVelvetBRDF(bsdfBuilder, velvet, weight, BSDFBUILDER_PHYSICAL, aovFuzz);
}

DEFINE_MATERIAL_SHADER(ND_sheen_bsdf, shade)
