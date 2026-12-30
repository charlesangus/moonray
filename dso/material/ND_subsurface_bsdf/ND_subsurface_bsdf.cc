// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_subsurface_bsdf.cc

#include "attributes.cc"
#include "labels.h"
#include "ND_subsurface_bsdf_ispc_stubs.h"

#include <moonray/rendering/shading/MaterialApi.h>

#include <string>

using namespace scene_rdl2::math;
using namespace moonray::shading;

RDL2_DSO_CLASS_BEGIN(ND_subsurface_bsdf, scene_rdl2::rdl2::Material)

public:
    ND_subsurface_bsdf(const scene_rdl2::rdl2::SceneClass& sceneClass,
                       const std::string& name);
    void update() override;

private:
    static void shade(const scene_rdl2::rdl2::Material* self,
                      moonray::shading::TLState* tls,
                      const State& state,
                      BsdfBuilder& bsdfBuilder);

    static Vec3f evalSubsurfaceNormal(const scene_rdl2::rdl2::Material* self,
                                      moonray::shading::TLState* tls,
                                      const State& state);

    ispc::ND_subsurface_bsdf mIspc; // must be the first data member, see MATERIAL_GET_ISPC_CPTR

RDL2_DSO_CLASS_END(ND_subsurface_bsdf)

ND_subsurface_bsdf::ND_subsurface_bsdf(const scene_rdl2::rdl2::SceneClass& sceneClass,
                                       const std::string& name) :
    Parent(sceneClass, name)
{
    mShadeFunc = ND_subsurface_bsdf::shade;
    mShadeFuncv = (scene_rdl2::rdl2::ShadeFuncv) ispc::ND_subsurface_bsdf_getShadeFunc();
    mIspc.mNormalMap = 0;
    mIspc.mSampleNormalFunc = 0;
    mIspc.mEvalSubsurfaceNormal = 0;
}

void
ND_subsurface_bsdf::update()
{
    const scene_rdl2::rdl2::SceneObject* object = get(attrNormal);
    const scene_rdl2::rdl2::NormalMap* normalMap =
        object ? object->asA<scene_rdl2::rdl2::NormalMap>() : nullptr;
    mIspc.mNormalMap = reinterpret_cast<intptr_t>(normalMap);
    mIspc.mSampleNormalFunc = normalMap ? reinterpret_cast<intptr_t>(normalMap->mSampleNormalFuncv) : 0;
    // The integrator runs this at each exit point, scalar even for vector
    // shading. Without a normal map it falls back to the exit point's shading
    // normal, which is what the function would return anyway.
    mIspc.mEvalSubsurfaceNormal =
        normalMap ? reinterpret_cast<intptr_t>(&ND_subsurface_bsdf::evalSubsurfaceNormal) : 0;
}

Vec3f
ND_subsurface_bsdf::evalSubsurfaceNormal(const scene_rdl2::rdl2::Material* self,
                                         moonray::shading::TLState* tls,
                                         const State& state)
{
    const ND_subsurface_bsdf* me = static_cast<const ND_subsurface_bsdf*>(self);
    return evalNormal(me, attrNormal, 1.f, tls, state);
}

void
ND_subsurface_bsdf::shade(const scene_rdl2::rdl2::Material* self,
                          moonray::shading::TLState* tls,
                          const State& state,
                          BsdfBuilder& bsdfBuilder)
{
    const ND_subsurface_bsdf* me = static_cast<const ND_subsurface_bsdf*>(self);

    const float weight = saturate(evalFloat(me, attrWeight, tls, state));
    const Color color = evalColor(me, attrColor, tls, state);
    const Color radius = evalColor(me, attrRadius, tls, state);
    const Vec3f N = evalNormal(me, attrNormal, 1.f, tls, state);

    // The BSSRDF carries this leaf, not the root, so the integrator evaluates
    // this leaf's normal at the exit points; it compares hit materials by the
    // root, which the leaf never sees.
    const NormalizedDiffusion diffusion(
        N, color, radius, me, nullptr,
        reinterpret_cast<scene_rdl2::rdl2::EvalNormalFunc>(me->mIspc.mEvalSubsurfaceNormal));
    bsdfBuilder.addNormalizedDiffusion(diffusion, weight, ispc::BSDFBUILDER_PHYSICAL, aovDiffuse);
}
