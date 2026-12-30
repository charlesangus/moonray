// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_generalized_schlick_bsdf.cc

#include "attributes.cc"
#include "labels.h"
#include "ND_generalized_schlick_bsdf_ispc_stubs.h"

#include <moonray/rendering/shading/MaterialApi.h>

#include <string>

using namespace scene_rdl2::math;
using namespace moonray::shading;

namespace {

enum ScatterMode { SCATTER_R = 0, SCATTER_T = 1, SCATTER_RT = 2 };

int
parseScatterMode(const std::string& mode)
{
    if (mode == "T") return SCATTER_T;
    if (mode == "RT") return SCATTER_RT;
    return SCATTER_R;
}

Vec3f
anisotropyTangent(const Vec3f& N, const Vec3f& tangent, const State& state)
{
    const Vec3f T = isZero(lengthSqr(tangent)) ? state.getdPds() : tangent;
    const Vec3f projected = T - N * dot(N, T);
    const float len = length(projected);
    // Any direction in the tangent plane is a valid frame when none is given.
    return len > sEpsilon ? projected / len : ReferenceFrame(N).getX();
}

float
iorFromReflectance(const Color& color0)
{
    // Schlick's inverse for an average F0; capped so a white color0 keeps a finite ior.
    const float f0 = clamp((color0.r + color0.g + color0.b) * (1.0f / 3.0f), 0.0f, 0.99f);
    const float s = sqrt(f0);
    return (1.0f + s) / (1.0f - s);
}

} // namespace

RDL2_DSO_CLASS_BEGIN(ND_generalized_schlick_bsdf, scene_rdl2::rdl2::Material)

public:
    ND_generalized_schlick_bsdf(const scene_rdl2::rdl2::SceneClass& sceneClass, const std::string& name);
    void update() override;

private:
    static void shade(const scene_rdl2::rdl2::Material* self,
                      moonray::shading::TLState* tls,
                      const State& state,
                      BsdfBuilder& bsdfBuilder);

    ispc::ND_generalized_schlick_bsdf mIspc; // must be the first data member, see MATERIAL_GET_ISPC_CPTR

RDL2_DSO_CLASS_END(ND_generalized_schlick_bsdf)

ND_generalized_schlick_bsdf::ND_generalized_schlick_bsdf(const scene_rdl2::rdl2::SceneClass& sceneClass,
                                       const std::string& name) :
    Parent(sceneClass, name)
{
    mShadeFunc = ND_generalized_schlick_bsdf::shade;
    mShadeFuncv = (scene_rdl2::rdl2::ShadeFuncv) ispc::ND_generalized_schlick_bsdf_getShadeFunc();
    mIspc.mNormalMap = 0;
    mIspc.mSampleNormalFunc = 0;
    mIspc.mScatterMode = SCATTER_R;
}

void
ND_generalized_schlick_bsdf::update()
{
    const scene_rdl2::rdl2::SceneObject* object = get(attrNormal);
    const scene_rdl2::rdl2::NormalMap* normalMap =
        object ? object->asA<scene_rdl2::rdl2::NormalMap>() : nullptr;
    mIspc.mNormalMap = reinterpret_cast<intptr_t>(normalMap);
    mIspc.mSampleNormalFunc = normalMap ? reinterpret_cast<intptr_t>(normalMap->mSampleNormalFuncv) : 0;
    mIspc.mScatterMode = parseScatterMode(get(attrScatterMode));
}

void
ND_generalized_schlick_bsdf::shade(const scene_rdl2::rdl2::Material* self,
                          moonray::shading::TLState* tls,
                          const State& state,
                          BsdfBuilder& bsdfBuilder)
{
    const ND_generalized_schlick_bsdf* me = static_cast<const ND_generalized_schlick_bsdf*>(self);

    const float weight = saturate(evalFloat(me, attrWeight, tls, state));
    const Color color0 = max(evalColor(me, attrColor0, tls, state), sBlack);
    const Vec2f alpha = evalVec2f(me, attrRoughness, tls, state);
    const Vec3f N = evalNormal(me, attrNormal, 1.f, tls, state);

    // MaterialX roughness is already alpha, and MoonRay's lobes square theirs.
    const float alphaU = clamp(alpha.x, 0.0f, 1.0f);
    const float alphaV = clamp(alpha.y, 0.0f, 1.0f);
    const float roughnessU = sqrt(alphaU);
    const float roughnessV = sqrt(alphaV);
    const bool isotropic = alphaU == alphaV;

    const ispc::MicrofacetDistribution dist = ispc::MICROFACET_DISTRIBUTION_GGX;
    const ispc::MicrofacetGeometric geom = ispc::MICROFACET_GEOMETRIC_SMITH;
    const int scatterMode = me->mIspc.mScatterMode;
    const Vec3f T = isotropic ? Vec3f(0.0f) :
        anisotropyTangent(N, evalVec3f(me, attrTangent, tls, state), state);

    // Reflection and transmission are separate adds so the transmission
    // sits under the reflection's 1 - F attenuation.
    if (scatterMode != SCATTER_T) {
        if (isotropic) {
            bsdfBuilder.addMicrofacetIsotropicBRDF(
                MicrofacetIsotropicBRDF(N, color0, roughnessU, dist, geom),
                weight, ispc::BSDFBUILDER_PHYSICAL, aovSpecular);
        } else {
            bsdfBuilder.addMicrofacetAnisotropicBRDF(
                MicrofacetAnisotropicBRDF(N, color0, roughnessU, roughnessV, T, dist, geom),
                weight, ispc::BSDFBUILDER_PHYSICAL, aovSpecular);
        }
    }

    if (scatterMode != SCATTER_R) {
        const float ior = iorFromReflectance(color0);
        if (isotropic) {
            bsdfBuilder.addMicrofacetIsotropicBTDF(
                MicrofacetIsotropicBTDF(N, ior, roughnessU, dist, geom, sWhite, 0.0f),
                weight, ispc::BSDFBUILDER_PHYSICAL, aovSpecularTransmission);
        } else {
            bsdfBuilder.addMicrofacetAnisotropicBTDF(
                MicrofacetAnisotropicBTDF(N, ior, roughnessU, roughnessV, T, dist, geom,
                                          sWhite, 0.0f),
                weight, ispc::BSDFBUILDER_PHYSICAL, aovSpecularTransmission);
        }
    }
}
