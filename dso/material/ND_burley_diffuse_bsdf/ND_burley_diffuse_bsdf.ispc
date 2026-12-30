// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_burley_diffuse_bsdf.ispc

#include "attributes.isph"
#include "labels.isph"

#include <moonray/rendering/shading/ispc/MaterialApi.isph>

struct ND_burley_diffuse_bsdf
{
    uniform intptr_t mNormalMap;
    uniform intptr_t mSampleNormalFunc;
};

export const uniform ND_burley_diffuse_bsdf * uniform
ND_burley_diffuse_bsdf_get(const uniform Material * uniform material)
{
    return MATERIAL_GET_ISPC_CPTR(ND_burley_diffuse_bsdf, material);
}

static void
shade(const uniform Material *      uniform  me,
            uniform ShadingTLState *uniform  tls,
      const varying State                   &state,
            varying BsdfBuilder             &bsdfBuilder)
{
    const uniform ND_burley_diffuse_bsdf * uniform data = ND_burley_diffuse_bsdf_get(me);

    const varying float weight = saturate(evalAttrWeight(me, tls, state));
    const varying Color color = evalAttrColor(me, tls, state);
    // MoonRay has no Burley lobe, so roughness is read as Oren-Nayar sigma,
    // which MoonRay's lobe takes as a fraction of 90 degrees.
    const varying float roughness = evalAttrRoughness(me, tls, state) * sTwoOverPi;
    const varying Vec3f N = evalNormal(me, tls, state,
                                       (const uniform NormalMap * uniform) data->mNormalMap,
                                       (uniform SampleNormalPtr) data->mSampleNormalFunc,
                                       1.f, NULL, NULL);

    varying OrenNayarBRDF orenNayar;
    OrenNayarBRDF_init(orenNayar, N, color, roughness);
    BsdfBuilder_addOrenNayarBRDF(bsdfBuilder, orenNayar, weight, BSDFBUILDER_PHYSICAL, aovDiffuse);
}

DEFINE_MATERIAL_SHADER(ND_burley_diffuse_bsdf, shade)
