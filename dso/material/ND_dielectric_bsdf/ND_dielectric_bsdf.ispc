// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_dielectric_bsdf.ispc

#include "attributes.isph"
#include "labels.isph"

#include <moonray/rendering/shading/ispc/MaterialApi.isph>

static const uniform int SCATTER_T = 1;
static const uniform int SCATTER_RT = 2;

struct ND_dielectric_bsdf
{
    uniform intptr_t mNormalMap;
    uniform intptr_t mSampleNormalFunc;
    uniform int mScatterMode;
};

export const uniform ND_dielectric_bsdf * uniform
ND_dielectric_bsdf_get(const uniform Material * uniform material)
{
    return MATERIAL_GET_ISPC_CPTR(ND_dielectric_bsdf, material);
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
    const uniform ND_dielectric_bsdf * uniform data = ND_dielectric_bsdf_get(me);

    const varying float weight = saturate(evalAttrWeight(me, tls, state));
    const varying Color tint = evalAttrTint(me, tls, state);
    const varying float ior = evalAttrIor(me, tls, state);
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
    const uniform int scatterMode = data->mScatterMode;
    // MoonRay's reflection lobes take no colour, so tint reaches only the
    // transmitted light and the reflection stays untinted.

    if (alphaU == alphaV) {
        if (scatterMode == SCATTER_T) {
            varying MicrofacetIsotropicBTDF btdf;
            MicrofacetIsotropicBTDF_init(btdf, N, ior, roughnessU, tint, 0.0f, dist, geom);
            BsdfBuilder_addMicrofacetIsotropicBTDF(bsdfBuilder, btdf, weight,
                                                   BSDFBUILDER_PHYSICAL, aovSpecularTransmission);
        } else if (scatterMode == SCATTER_RT) {
            varying MicrofacetIsotropicBSDF bsdf;
            MicrofacetIsotropicBSDF_init(bsdf, N, ior, roughnessU, dist, geom, tint, 0.0f,
                                         ior, 1.0f, 1.0f);
            BsdfBuilder_addMicrofacetIsotropicBSDF(bsdfBuilder, bsdf, weight, BSDFBUILDER_PHYSICAL,
                                                   aovSpecular, aovSpecularTransmission);
        } else {
            varying MicrofacetIsotropicBRDF brdf;
            MicrofacetIsotropicBRDF_init(brdf, N, ior, roughnessU, dist, geom);
            BsdfBuilder_addMicrofacetIsotropicBRDF(bsdfBuilder, brdf, weight,
                                                   BSDFBUILDER_PHYSICAL, aovSpecular);
        }
    } else {
        const varying Vec3f T = anisotropyTangent(N, evalAttrTangent(me, tls, state), state);
        if (scatterMode == SCATTER_T) {
            varying MicrofacetAnisotropicBTDF btdf;
            MicrofacetAnisotropicBTDF_init(btdf, N, ior, roughnessU, roughnessV, T, tint, 0.0f,
                                           dist, geom);
            BsdfBuilder_addMicrofacetAnisotropicBTDF(bsdfBuilder, btdf, weight,
                                                     BSDFBUILDER_PHYSICAL, aovSpecularTransmission);
        } else if (scatterMode == SCATTER_RT) {
            varying MicrofacetAnisotropicBSDF bsdf;
            MicrofacetAnisotropicBSDF_init(bsdf, N, ior, roughnessU, roughnessV, T, dist, geom,
                                           tint, 0.0f, ior, 1.0f, 1.0f);
            BsdfBuilder_addMicrofacetAnisotropicBSDF(bsdfBuilder, bsdf, weight, BSDFBUILDER_PHYSICAL,
                                                     aovSpecular, aovSpecularTransmission);
        } else {
            varying MicrofacetAnisotropicBRDF brdf;
            MicrofacetAnisotropicBRDF_init(brdf, N, ior, roughnessU, roughnessV, T, dist, geom);
            BsdfBuilder_addMicrofacetAnisotropicBRDF(bsdfBuilder, brdf, weight,
                                                     BSDFBUILDER_PHYSICAL, aovSpecular);
        }
    }
}

DEFINE_MATERIAL_SHADER(ND_dielectric_bsdf, shade)
