// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_conductor_bsdf.cc

#include "attributes.cc"
#include "labels.h"
#include "ND_conductor_bsdf_ispc_stubs.h"

#include <moonray/rendering/shading/MaterialApi.h>

#include <string>

using namespace scene_rdl2::math;
using namespace moonray::shading;

namespace {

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

RDL2_DSO_CLASS_BEGIN(ND_conductor_bsdf, scene_rdl2::rdl2::Material)

public:
    ND_conductor_bsdf(const scene_rdl2::rdl2::SceneClass& sceneClass, const std::string& name);
    void update() override;

private:
    static void shade(const scene_rdl2::rdl2::Material* self,
                      moonray::shading::TLState* tls,
                      const State& state,
                      BsdfBuilder& bsdfBuilder);

    ispc::ND_conductor_bsdf mIspc; // must be the first data member, see MATERIAL_GET_ISPC_CPTR

RDL2_DSO_CLASS_END(ND_conductor_bsdf)

ND_conductor_bsdf::ND_conductor_bsdf(const scene_rdl2::rdl2::SceneClass& sceneClass,
                                       const std::string& name) :
    Parent(sceneClass, name)
{
    mShadeFunc = ND_conductor_bsdf::shade;
    mShadeFuncv = (scene_rdl2::rdl2::ShadeFuncv) ispc::ND_conductor_bsdf_getShadeFunc();
    mIspc.mNormalMap = 0;
    mIspc.mSampleNormalFunc = 0;
}

void
ND_conductor_bsdf::update()
{
    const scene_rdl2::rdl2::SceneObject* object = get(attrNormal);
    const scene_rdl2::rdl2::NormalMap* normalMap =
        object ? object->asA<scene_rdl2::rdl2::NormalMap>() : nullptr;
    mIspc.mNormalMap = reinterpret_cast<intptr_t>(normalMap);
    mIspc.mSampleNormalFunc = normalMap ? reinterpret_cast<intptr_t>(normalMap->mSampleNormalFuncv) : 0;
}

void
ND_conductor_bsdf::shade(const scene_rdl2::rdl2::Material* self,
                          moonray::shading::TLState* tls,
                          const State& state,
                          BsdfBuilder& bsdfBuilder)
{
    const ND_conductor_bsdf* me = static_cast<const ND_conductor_bsdf*>(self);

    const float weight = saturate(evalFloat(me, attrWeight, tls, state));
    const Color ior = evalColor(me, attrIor, tls, state);
    const Color extinction = evalColor(me, attrExtinction, tls, state);
    const Vec2f alpha = evalVec2f(me, attrRoughness, tls, state);
    const Vec3f N = evalNormal(me, attrNormal, 1.f, tls, state);

    // MaterialX roughness is already alpha, and MoonRay's lobes square theirs.
    const float alphaU = clamp(alpha.x, 0.0f, 1.0f);
    const float alphaV = clamp(alpha.y, 0.0f, 1.0f);
    const float roughnessU = sqrt(alphaU);
    const float roughnessV = sqrt(alphaV);

    const ispc::MicrofacetDistribution dist = ispc::MICROFACET_DISTRIBUTION_GGX;
    const ispc::MicrofacetGeometric geom = ispc::MICROFACET_GEOMETRIC_SMITH;

    if (alphaU == alphaV) {
        bsdfBuilder.addMicrofacetIsotropicBRDF(
            MicrofacetIsotropicBRDF(ior, extinction, N, roughnessU, dist, geom),
            weight, ispc::BSDFBUILDER_PHYSICAL, aovSpecular);
        return;
    }

    const Vec3f T = anisotropyTangent(N, evalVec3f(me, attrTangent, tls, state), state);
    bsdfBuilder.addMicrofacetAnisotropicBRDF(
        MicrofacetAnisotropicBRDF(ior, extinction, N, roughnessU, roughnessV, T, dist, geom),
        weight, ispc::BSDFBUILDER_PHYSICAL, aovSpecular);
}
