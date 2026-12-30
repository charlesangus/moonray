// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_generalized_schlick_bsdf.ispc

#include "attributes.isph"
#include "labels.isph"

#include <moonray/rendering/shading/ispc/MaterialApi.isph>

static const uniform int SCATTER_R = 0;
static const uniform int SCATTER_T = 1;

struct ND_generalized_schlick_bsdf
{
    uniform intptr_t mNormalMap;
    uniform intptr_t mSampleNormalFunc;
    uniform int mScatterMode;
};

export const uniform ND_generalized_schlick_bsdf * uniform
ND_generalized_schlick_bsdf_get(const uniform Material * uniform material)
{
    return MATERIAL_GET_ISPC_CPTR(ND_generalized_schlick_bsdf, material);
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

static varying float
iorFromReflectance(const varying Color& color0)
{
    // Schlick's inverse for an average F0; capped so a white color0 keeps a finite ior.
    const varying float f0 = clamp((color0.r + color0.g + color0.b) * (1.0f / 3.0f), 0.0f, 0.99f);
    const varying float s = sqrt(f0);
    return (1.0f + s) / (1.0f - s);
}

static void
shade(const uniform Material *      uniform  me,
            uniform ShadingTLState *uniform  tls,
      const varying State                   &state,
            varying BsdfBuilder             &bsdfBuilder)
{
    const uniform ND_generalized_schlick_bsdf * uniform data = ND_generalized_schlick_bsdf_get(me);

    const varying float weight = saturate(evalAttrWeight(me, tls, state));
    const varying Color color0 = max(evalAttrColor0(me, tls, state), sBlack);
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
    const varying bool isotropic = alphaU == alphaV;

    const uniform MicrofacetDistribution dist = MICROFACET_DISTRIBUTION_GGX;
    const uniform MicrofacetGeometric geom = MICROFACET_GEOMETRIC_SMITH;
    const uniform int scatterMode = data->mScatterMode;
    varying Vec3f T = Vec3f_ctor(0.0f);
    if (!isotropic) {
        T = anisotropyTangent(N, evalAttrTangent(me, tls, state), state);
    }

    // Reflection and transmission are separate adds so the transmission
    // sits under the reflection's 1 - F attenuation.
    if (scatterMode != SCATTER_T) {
        if (isotropic) {
            varying MicrofacetIsotropicBRDF brdf;
            MicrofacetIsotropicBRDF_init(brdf, N, color0, roughnessU, dist, geom);
            BsdfBuilder_addMicrofacetIsotropicBRDF(bsdfBuilder, brdf, weight,
                                                   BSDFBUILDER_PHYSICAL, aovSpecular);
        } else {
            varying MicrofacetAnisotropicBRDF brdf;
            MicrofacetAnisotropicBRDF_init(brdf, N, color0, roughnessU, roughnessV, T, dist, geom);
            BsdfBuilder_addMicrofacetAnisotropicBRDF(bsdfBuilder, brdf, weight,
                                                     BSDFBUILDER_PHYSICAL, aovSpecular);
        }
    }

    if (scatterMode != SCATTER_R) {
        const varying Color white = sWhite;
        const varying float ior = iorFromReflectance(color0);
        if (isotropic) {
            varying MicrofacetIsotropicBTDF btdf;
            MicrofacetIsotropicBTDF_init(btdf, N, ior, roughnessU, white, 0.0f, dist, geom);
            BsdfBuilder_addMicrofacetIsotropicBTDF(bsdfBuilder, btdf, weight,
                                                   BSDFBUILDER_PHYSICAL, aovSpecularTransmission);
        } else {
            varying MicrofacetAnisotropicBTDF btdf;
            MicrofacetAnisotropicBTDF_init(btdf, N, ior, roughnessU, roughnessV, T, white, 0.0f,
                                           dist, geom);
            BsdfBuilder_addMicrofacetAnisotropicBTDF(bsdfBuilder, btdf, weight,
                                                     BSDFBUILDER_PHYSICAL, aovSpecularTransmission);
        }
    }
}

DEFINE_MATERIAL_SHADER(ND_generalized_schlick_bsdf, shade)
