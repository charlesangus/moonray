// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file TestLobeMaterial.cc

#include "attributes.cc"
#include "TestLobeMaterial_ispc_stubs.h"

#include <moonray/rendering/shading/MaterialApi.h>

#include <string>

using namespace scene_rdl2::math;
using namespace moonray::shading;

RDL2_DSO_CLASS_BEGIN(TestLobeMaterial, scene_rdl2::rdl2::Material)

public:
    TestLobeMaterial(const scene_rdl2::rdl2::SceneClass& sceneClass, const std::string& name);

private:
    static void shade(const scene_rdl2::rdl2::Material* self,
                      moonray::shading::TLState* tls,
                      const State& state,
                      BsdfBuilder& bsdfBuilder);

RDL2_DSO_CLASS_END(TestLobeMaterial)

TestLobeMaterial::TestLobeMaterial(const scene_rdl2::rdl2::SceneClass& sceneClass,
                                   const std::string& name) :
    Parent(sceneClass, name)
{
    mShadeFunc = TestLobeMaterial::shade;
    mShadeFuncv = (scene_rdl2::rdl2::ShadeFuncv) ispc::TestLobeMaterial_getShadeFunc();
}

void
TestLobeMaterial::shade(const scene_rdl2::rdl2::Material* self,
                        moonray::shading::TLState* tls,
                        const State& state,
                        BsdfBuilder& bsdfBuilder)
{
    const TestLobeMaterial* me = static_cast<const TestLobeMaterial*>(self);
    const Vec3f& N = state.getN();
    const float weight = evalFloat(me, attrWeight, tls, state);
    if (me->get(attrMirror)) {
        bsdfBuilder.addMirrorBRDF(MirrorBRDF(N, 1.5f), weight, ispc::BSDFBUILDER_PHYSICAL, 0);
    } else {
        bsdfBuilder.addLambertianBRDF(LambertianBRDF(N, Color(0.5f)), weight,
                                      ispc::BSDFBUILDER_PHYSICAL, 0);
    }
}
