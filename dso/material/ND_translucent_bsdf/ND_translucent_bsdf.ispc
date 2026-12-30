// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_translucent_bsdf.ispc

#include "attributes.isph"
#include "labels.isph"

#include <moonray/rendering/shading/ispc/MaterialApi.isph>

struct ND_translucent_bsdf
{
    uniform intptr_t mNormalMap;
    uniform intptr_t mSampleNormalFunc;
};

export const uniform ND_translucent_bsdf * uniform
ND_translucent_bsdf_get(const uniform Material * uniform material)
{
    return MATERIAL_GET_ISPC_CPTR(ND_translucent_bsdf, material);
}

static void
shade(const uniform Material *      uniform  me,
            uniform ShadingTLState *uniform  tls,
      const varying State                   &state,
            varying BsdfBuilder             &bsdfBuilder)
{
    const uniform ND_translucent_bsdf * uniform data = ND_translucent_bsdf_get(me);

    const varying float weight = saturate(evalAttrWeight(me, tls, state));
    const varying Color color = evalAttrColor(me, tls, state);
    const varying Vec3f N = evalNormal(me, tls, state,
                                       (const uniform NormalMap * uniform) data->mNormalMap,
                                       (uniform SampleNormalPtr) data->mSampleNormalFunc,
                                       1.f, NULL, NULL);

    // The lobe scatters into the hemisphere of the normal it is given.
    varying LambertianBTDF translucent;
    LambertianBTDF_init(translucent, neg(N), color);
    BsdfBuilder_addLambertianBTDF(bsdfBuilder, translucent, weight, BSDFBUILDER_PHYSICAL,
                                  aovDiffuseTransmission);
}

DEFINE_MATERIAL_SHADER(ND_translucent_bsdf, shade)
