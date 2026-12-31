// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_dielectric_bsdf.cc

#include "attributes.cc"
#include "labels.h"
#include "ND_dielectric_bsdf_ispc_stubs.h"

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

} // namespace

RDL2_DSO_CLASS_BEGIN(ND_dielectric_bsdf, scene_rdl2::rdl2::Material)

public:
    ND_dielectric_bsdf(const scene_rdl2::rdl2::SceneClass& sceneClass, const std::string& name);
    void update() override;

private:
    static void shade(const scene_rdl2::rdl2::Material* self,
                      moonray::shading::TLState* tls,
                      const State& state,
                      BsdfBuilder& bsdfBuilder);

    ispc::ND_dielectric_bsdf mIspc; // must be the first data member, see MATERIAL_GET_ISPC_CPTR

RDL2_DSO_CLASS_END(ND_dielectric_bsdf)

ND_dielectric_bsdf::ND_dielectric_bsdf(const scene_rdl2::rdl2::SceneClass& sceneClass,
                                       const std::string& name) :
    Parent(sceneClass, name)
{
    mShadeFunc = ND_dielectric_bsdf::shade;
    mShadeFuncv = (scene_rdl2::rdl2::ShadeFuncv) ispc::ND_dielectric_bsdf_getShadeFunc();
    mIspc.mNormalMap = 0;
    mIspc.mSampleNormalFunc = 0;
    mIspc.mScatterMode = SCATTER_R;
}

void
ND_dielectric_bsdf::update()
{
    const scene_rdl2::rdl2::SceneObject* object = get(attrNormal);
    const scene_rdl2::rdl2::NormalMap* normalMap =
        object ? object->asA<scene_rdl2::rdl2::NormalMap>() : nullptr;
    mIspc.mNormalMap = reinterpret_cast<intptr_t>(normalMap);
    mIspc.mSampleNormalFunc = normalMap ? reinterpret_cast<intptr_t>(normalMap->mSampleNormalFuncv) : 0;
    mIspc.mScatterMode = parseScatterMode(get(attrScatterMode));
}

void
ND_dielectric_bsdf::shade(const scene_rdl2::rdl2::Material* self,
                          moonray::shading::TLState* tls,
                          const State& state,
                          BsdfBuilder& bsdfBuilder)
{
    const ND_dielectric_bsdf* me = static_cast<const ND_dielectric_bsdf*>(self);

    const float weight = saturate(evalFloat(me, attrWeight, tls, state));
    const Color tint = evalColor(me, attrTint, tls, state);
    const float ior = evalFloat(me, attrIor, tls, state);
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
    // MoonRay's reflection lobes take no colour, so tint reaches only the
    // transmitted light and the reflection stays untinted.

    if (isotropic) {
        if (scatterMode == SCATTER_T) {
            bsdfBuilder.addMicrofacetIsotropicBTDF(
                MicrofacetIsotropicBTDF(N, ior, roughnessU, dist, geom, tint, 0.0f),
                weight, ispc::BSDFBUILDER_PHYSICAL, aovSpecularTransmission);
        } else if (scatterMode == SCATTER_RT) {
            bsdfBuilder.addMicrofacetIsotropicBSDF(
                MicrofacetIsotropicBSDF(N, ior, roughnessU, dist, geom, tint, 0.0f,
                                        ior, 1.0f, 1.0f),
                weight, ispc::BSDFBUILDER_PHYSICAL, aovSpecular, aovSpecularTransmission);
        } else {
            bsdfBuilder.addMicrofacetIsotropicBRDF(
                MicrofacetIsotropicBRDF(N, ior, roughnessU, dist, geom),
                weight, ispc::BSDFBUILDER_PHYSICAL, aovSpecular);
        }
        return;
    }

    const Vec3f T = anisotropyTangent(N, evalVec3f(me, attrTangent, tls, state), state);
    if (scatterMode == SCATTER_T) {
        bsdfBuilder.addMicrofacetAnisotropicBTDF(
            MicrofacetAnisotropicBTDF(N, ior, roughnessU, roughnessV, T, dist, geom, tint, 0.0f),
            weight, ispc::BSDFBUILDER_PHYSICAL, aovSpecularTransmission);
    } else if (scatterMode == SCATTER_RT) {
        bsdfBuilder.addMicrofacetAnisotropicBSDF(
            MicrofacetAnisotropicBSDF(N, ior, roughnessU, roughnessV, T, dist, geom, tint, 0.0f,
                                      ior, 1.0f, 1.0f),
            weight, ispc::BSDFBUILDER_PHYSICAL, aovSpecular, aovSpecularTransmission);
    } else {
        bsdfBuilder.addMicrofacetAnisotropicBRDF(
            MicrofacetAnisotropicBRDF(N, ior, roughnessU, roughnessV, T, dist, geom),
            weight, ispc::BSDFBUILDER_PHYSICAL, aovSpecular);
    }
}
