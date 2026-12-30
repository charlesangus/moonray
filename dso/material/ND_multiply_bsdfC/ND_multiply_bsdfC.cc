// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_multiply_bsdfC.cc

#include "attributes.cc"
#include "ND_multiply_bsdfC_ispc_stubs.h"

#include <moonray/rendering/shading/EvalShader.h>
#include <moonray/rendering/shading/MaterialApi.h>

#include <string>

using namespace scene_rdl2::math;
using namespace moonray::shading;

RDL2_DSO_CLASS_BEGIN(ND_multiply_bsdfC, scene_rdl2::rdl2::Material)

public:
    ND_multiply_bsdfC(const scene_rdl2::rdl2::SceneClass& sceneClass, const std::string& name);
    void update() override;

private:
    static void shade(const scene_rdl2::rdl2::Material* self,
                      moonray::shading::TLState* tls,
                      const State& state,
                      BsdfBuilder& bsdfBuilder);

    static float ior(const scene_rdl2::rdl2::Material* self,
                     moonray::shading::TLState* tls,
                     const moonray::shading::State& state);

    const scene_rdl2::rdl2::Material* in1() const
    {
        return reinterpret_cast<const scene_rdl2::rdl2::Material*>(mIspc.mIn1);
    }

    ispc::ND_multiply_bsdfC mIspc; // must be the first data member, see MATERIAL_GET_ISPC_CPTR

RDL2_DSO_CLASS_END(ND_multiply_bsdfC)

ND_multiply_bsdfC::ND_multiply_bsdfC(const scene_rdl2::rdl2::SceneClass& sceneClass,
                                     const std::string& name) :
    Parent(sceneClass, name)
{
    mShadeFunc = ND_multiply_bsdfC::shade;
    mShadeFuncv = (scene_rdl2::rdl2::ShadeFuncv) ispc::ND_multiply_bsdfC_getShadeFunc();
    mIorFunc = ND_multiply_bsdfC::ior;
    mIspc.mIn1 = 0;
}

void
ND_multiply_bsdfC::update()
{
    const scene_rdl2::rdl2::SceneObject* in1 = get(attrIn1);
    mIspc.mIn1 = in1 ? reinterpret_cast<intptr_t>(in1->asA<scene_rdl2::rdl2::Material>()) : 0;
}

void
ND_multiply_bsdfC::shade(const scene_rdl2::rdl2::Material* self,
                         moonray::shading::TLState* tls,
                         const State& state,
                         BsdfBuilder& bsdfBuilder)
{
    const ND_multiply_bsdfC* me = static_cast<const ND_multiply_bsdfC*>(self);
    const scene_rdl2::rdl2::Material* in1 = me->in1();
    if (!in1) {
        return;
    }

    const Color weight = evalColor(me, attrIn2, tls, state);
    const Color clamped(saturate(weight.r), saturate(weight.g), saturate(weight.b));
    if (bsdfBuilder.startBranch(clamped)) {
        moonray::shading::shade(self, in1, tls, state, bsdfBuilder);
    }
    bsdfBuilder.endBranches();
}

float
ND_multiply_bsdfC::ior(const scene_rdl2::rdl2::Material* self,
                       moonray::shading::TLState* tls,
                       const moonray::shading::State& state)
{
    const ND_multiply_bsdfC* me = static_cast<const ND_multiply_bsdfC*>(self);
    return me->in1() ? moonray::shading::ior(self, me->in1(), tls, state) : 1.f;
}
