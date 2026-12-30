// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_sheen_bsdf.cc

#include "attributes.cc"
#include "labels.h"
#include "ND_sheen_bsdf_ispc_stubs.h"

#include <moonray/rendering/shading/MaterialApi.h>

#include <string>

using namespace scene_rdl2::math;
using namespace moonray::shading;

RDL2_DSO_CLASS_BEGIN(ND_sheen_bsdf, scene_rdl2::rdl2::Material)

public:
    ND_sheen_bsdf(const scene_rdl2::rdl2::SceneClass& sceneClass, const std::string& name);
    void update() override;

private:
    static void shade(const scene_rdl2::rdl2::Material* self,
                      moonray::shading::TLState* tls,
                      const State& state,
                      BsdfBuilder& bsdfBuilder);

    ispc::ND_sheen_bsdf mIspc; // must be the first data member, see MATERIAL_GET_ISPC_CPTR

RDL2_DSO_CLASS_END(ND_sheen_bsdf)

ND_sheen_bsdf::ND_sheen_bsdf(const scene_rdl2::rdl2::SceneClass& sceneClass,
                             const std::string& name) :
    Parent(sceneClass, name)
{
    mShadeFunc = ND_sheen_bsdf::shade;
    mShadeFuncv = (scene_rdl2::rdl2::ShadeFuncv) ispc::ND_sheen_bsdf_getShadeFunc();
    mIspc.mNormalMap = 0;
    mIspc.mSampleNormalFunc = 0;
}

void
ND_sheen_bsdf::update()
{
    const scene_rdl2::rdl2::SceneObject* object = get(attrNormal);
    const scene_rdl2::rdl2::NormalMap* normalMap =
        object ? object->asA<scene_rdl2::rdl2::NormalMap>() : nullptr;
    mIspc.mNormalMap = reinterpret_cast<intptr_t>(normalMap);
    mIspc.mSampleNormalFunc = normalMap ? reinterpret_cast<intptr_t>(normalMap->mSampleNormalFuncv) : 0;
}

void
ND_sheen_bsdf::shade(const scene_rdl2::rdl2::Material* self,
                     moonray::shading::TLState* tls,
                     const State& state,
                     BsdfBuilder& bsdfBuilder)
{
    const ND_sheen_bsdf* me = static_cast<const ND_sheen_bsdf*>(self);

    const float weight = saturate(evalFloat(me, attrWeight, tls, state));
    const Color color = evalColor(me, attrColor, tls, state);
    const float roughness = evalFloat(me, attrRoughness, tls, state);
    const Vec3f N = evalNormal(me, attrNormal, 1.f, tls, state);

    // Absorbing fibers leave the colour out of the attenuation, so the layers
    // beneath see 1 - weight * albedo, as MaterialX's sheen throughput is.
    bsdfBuilder.addVelvetBRDF(VelvetBRDF(N, roughness, color, true), weight,
                              ispc::BSDFBUILDER_PHYSICAL, aovFuzz);
}
