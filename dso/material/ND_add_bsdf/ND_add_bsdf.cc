// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_add_bsdf.cc

#include "attributes.cc"
#include "ND_add_bsdf_ispc_stubs.h"

#include <moonray/rendering/shading/EvalShader.h>
#include <moonray/rendering/shading/MaterialApi.h>

#include <string>

using namespace scene_rdl2::math;
using namespace moonray::shading;

RDL2_DSO_CLASS_BEGIN(ND_add_bsdf, scene_rdl2::rdl2::Material)

public:
    ND_add_bsdf(const scene_rdl2::rdl2::SceneClass& sceneClass, const std::string& name);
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
    const scene_rdl2::rdl2::Material* in2() const
    {
        return reinterpret_cast<const scene_rdl2::rdl2::Material*>(mIspc.mIn2);
    }

    ispc::ND_add_bsdf mIspc; // must be the first data member, see MATERIAL_GET_ISPC_CPTR

RDL2_DSO_CLASS_END(ND_add_bsdf)

namespace {

intptr_t
materialPtr(const scene_rdl2::rdl2::SceneObject* object)
{
    return object ? reinterpret_cast<intptr_t>(object->asA<scene_rdl2::rdl2::Material>()) : 0;
}

} // namespace

ND_add_bsdf::ND_add_bsdf(const scene_rdl2::rdl2::SceneClass& sceneClass,
                         const std::string& name) :
    Parent(sceneClass, name)
{
    mShadeFunc = ND_add_bsdf::shade;
    mShadeFuncv = (scene_rdl2::rdl2::ShadeFuncv) ispc::ND_add_bsdf_getShadeFunc();
    mIorFunc = ND_add_bsdf::ior;
    mIspc.mIn1 = 0;
    mIspc.mIn2 = 0;
}

void
ND_add_bsdf::update()
{
    mIspc.mIn1 = materialPtr(get(attrIn1));
    mIspc.mIn2 = materialPtr(get(attrIn2));
}

void
ND_add_bsdf::shade(const scene_rdl2::rdl2::Material* self,
                   moonray::shading::TLState* tls,
                   const State& state,
                   BsdfBuilder& bsdfBuilder)
{
    const ND_add_bsdf* me = static_cast<const ND_add_bsdf*>(self);
    const scene_rdl2::rdl2::Material* in1 = me->in1();
    const scene_rdl2::rdl2::Material* in2 = me->in2();
    if (!in1 && !in2) {
        return;
    }

    if (bsdfBuilder.startBranch(Color(1.f)) && in1) {
        moonray::shading::shade(self, in1, tls, state, bsdfBuilder);
    }
    if (bsdfBuilder.nextBranch(Color(1.f)) && in2) {
        moonray::shading::shade(self, in2, tls, state, bsdfBuilder);
    }
    bsdfBuilder.endBranches();
}

float
ND_add_bsdf::ior(const scene_rdl2::rdl2::Material* self,
                 moonray::shading::TLState* tls,
                 const moonray::shading::State& state)
{
    const ND_add_bsdf* me = static_cast<const ND_add_bsdf*>(self);
    const scene_rdl2::rdl2::Material* child = me->in1() ? me->in1() : me->in2();
    return child ? moonray::shading::ior(self, child, tls, state) : 1.f;
}
