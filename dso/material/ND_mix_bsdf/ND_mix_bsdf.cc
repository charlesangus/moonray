// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_mix_bsdf.cc

#include "attributes.cc"
#include "ND_mix_bsdf_ispc_stubs.h"

#include <moonray/rendering/shading/EvalShader.h>
#include <moonray/rendering/shading/MaterialApi.h>

#include <string>

using namespace scene_rdl2::math;
using namespace moonray::shading;

RDL2_DSO_CLASS_BEGIN(ND_mix_bsdf, scene_rdl2::rdl2::Material)

public:
    ND_mix_bsdf(const scene_rdl2::rdl2::SceneClass& sceneClass, const std::string& name);
    void update() override;

private:
    static void shade(const scene_rdl2::rdl2::Material* self,
                      moonray::shading::TLState* tls,
                      const State& state,
                      BsdfBuilder& bsdfBuilder);

    static float ior(const scene_rdl2::rdl2::Material* self,
                     moonray::shading::TLState* tls,
                     const moonray::shading::State& state);

    const scene_rdl2::rdl2::Material* fg() const
    {
        return reinterpret_cast<const scene_rdl2::rdl2::Material*>(mIspc.mFg);
    }
    const scene_rdl2::rdl2::Material* bg() const
    {
        return reinterpret_cast<const scene_rdl2::rdl2::Material*>(mIspc.mBg);
    }

    ispc::ND_mix_bsdf mIspc; // must be the first data member, see MATERIAL_GET_ISPC_CPTR

RDL2_DSO_CLASS_END(ND_mix_bsdf)

namespace {

intptr_t
materialPtr(const scene_rdl2::rdl2::SceneObject* object)
{
    return object ? reinterpret_cast<intptr_t>(object->asA<scene_rdl2::rdl2::Material>()) : 0;
}

} // namespace

ND_mix_bsdf::ND_mix_bsdf(const scene_rdl2::rdl2::SceneClass& sceneClass,
                         const std::string& name) :
    Parent(sceneClass, name)
{
    mShadeFunc = ND_mix_bsdf::shade;
    mShadeFuncv = (scene_rdl2::rdl2::ShadeFuncv) ispc::ND_mix_bsdf_getShadeFunc();
    mIorFunc = ND_mix_bsdf::ior;
    mIspc.mFg = 0;
    mIspc.mBg = 0;
}

void
ND_mix_bsdf::update()
{
    mIspc.mFg = materialPtr(get(attrFg));
    mIspc.mBg = materialPtr(get(attrBg));
}

void
ND_mix_bsdf::shade(const scene_rdl2::rdl2::Material* self,
                   moonray::shading::TLState* tls,
                   const State& state,
                   BsdfBuilder& bsdfBuilder)
{
    const ND_mix_bsdf* me = static_cast<const ND_mix_bsdf*>(self);
    const scene_rdl2::rdl2::Material* fg = me->fg();
    const scene_rdl2::rdl2::Material* bg = me->bg();
    if (!fg && !bg) {
        return;
    }

    const float mix = saturate(evalFloat(me, attrMix, tls, state));
    if (bsdfBuilder.startBranch(Color(1.f - mix)) && bg) {
        moonray::shading::shade(self, bg, tls, state, bsdfBuilder);
    }
    if (bsdfBuilder.nextBranch(Color(mix)) && fg) {
        moonray::shading::shade(self, fg, tls, state, bsdfBuilder);
    }
    bsdfBuilder.endBranches();
}

float
ND_mix_bsdf::ior(const scene_rdl2::rdl2::Material* self,
                 moonray::shading::TLState* tls,
                 const moonray::shading::State& state)
{
    const ND_mix_bsdf* me = static_cast<const ND_mix_bsdf*>(self);
    const scene_rdl2::rdl2::Material* fg = me->fg();
    const scene_rdl2::rdl2::Material* bg = me->bg();
    const bool fgWins = evalFloat(me, attrMix, tls, state) >= 0.5f;
    const scene_rdl2::rdl2::Material* child = (fgWins && fg) || !bg ? fg : bg;
    return child ? moonray::shading::ior(self, child, tls, state) : 1.f;
}
