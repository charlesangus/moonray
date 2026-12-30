// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_conductor_bsdf.ispc

#include "attributes.isph"
#include "labels.isph"

#include <moonray/rendering/shading/ispc/MaterialApi.isph>

struct ND_conductor_bsdf
{
    uniform intptr_t mNormalMap;
    uniform intptr_t mSampleNormalFunc;
};

export const uniform ND_conductor_bsdf * uniform
ND_conductor_bsdf_get(const uniform Material * uniform material)
{
    return MATERIAL_GET_ISPC_CPTR(ND_conductor_bsdf, material);
}

static varying Vec3f
anisotropyTangent(const varying Vec3f& N, const varying Vec3f& tangent, const varying State& state)
{
    varying Vec3f T = tangent;
    if (isZero(lengthSqr(T))) {
        T = state.mdPds;
    }
    const varying Vec3f projected = T - N * dot(N, T);
    const varying float len = length(projected);
    // Any direction in the tangent plane is a valid frame when none is given.
    if (len > sEpsilon) {
        return projected / len;
    }
    const varying ReferenceFrame frame = ReferenceFrame_ctor(N);
    return frame.mX;
}

static void
shade(const uniform Material *      uniform  me,
            uniform ShadingTLState *uniform  tls,
      const varying State                   &state,
            varying BsdfBuilder             &bsdfBuilder)
{
    const uniform ND_conductor_bsdf * uniform data = ND_conductor_bsdf_get(me);

    const varying float weight = saturate(evalAttrWeight(me, tls, state));
    const varying Color ior = evalAttrIor(me, tls, state);
    const varying Color extinction = evalAttrExtinction(me, tls, state);
    const varying Vec2f alpha = evalAttrRoughness(me, tls, state);
    const varying Vec3f N = evalNormal(me, tls, state,
                                       (const uniform NormalMap * uniform) data->mNormalMap,
                                       (uniform SampleNormalPtr) data->mSampleNormalFunc,
                                       1.f, NULL, NULL);

    // MaterialX roughness is already alpha, and MoonRay's lobes square theirs.
    const varying float alphaU = clamp(alpha.x, 0.0f, 1.0f);
    const varying float alphaV = clamp(alpha.y, 0.0f, 1.0f);
    const varying float roughnessU = sqrt(alphaU);
    const varying float roughnessV = sqrt(alphaV);

    const uniform MicrofacetDistribution dist = MICROFACET_DISTRIBUTION_GGX;
    const uniform MicrofacetGeometric geom = MICROFACET_GEOMETRIC_SMITH;

    if (alphaU == alphaV) {
        varying MicrofacetIsotropicBRDF brdf;
        MicrofacetIsotropicBRDF_init(brdf, ior, extinction, N, roughnessU, dist, geom);
        BsdfBuilder_addMicrofacetIsotropicBRDF(bsdfBuilder, brdf, weight,
                                               BSDFBUILDER_PHYSICAL, aovSpecular);
    } else {
        const varying Vec3f T = anisotropyTangent(N, evalAttrTangent(me, tls, state), state);
        varying MicrofacetAnisotropicBRDF brdf;
        MicrofacetAnisotropicBRDF_init(brdf, ior, extinction, N, roughnessU, roughnessV, T,
                                       dist, geom);
        BsdfBuilder_addMicrofacetAnisotropicBRDF(bsdfBuilder, brdf, weight,
                                                 BSDFBUILDER_PHYSICAL, aovSpecular);
    }
}

DEFINE_MATERIAL_SHADER(ND_conductor_bsdf, shade)
