// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_surface.cc

#include "attributes.cc"
#include "ND_surface_ispc_stubs.h"

#include <moonray/rendering/shading/EvalShader.h>
#include <moonray/rendering/shading/MaterialApi.h>

#include <string>

using namespace scene_rdl2::math;
using namespace moonray::shading;

RDL2_DSO_CLASS_BEGIN(ND_surface, scene_rdl2::rdl2::Material)

public:
    ND_surface(const scene_rdl2::rdl2::SceneClass& sceneClass, const std::string& name);
    void update() override;

private:
    static void shade(const scene_rdl2::rdl2::Material* self,
                      moonray::shading::TLState* tls,
                      const State& state,
                      BsdfBuilder& bsdfBuilder);

    static float presence(const scene_rdl2::rdl2::Material* self,
                          moonray::shading::TLState* tls,
                          const moonray::shading::State& state);

    static float ior(const scene_rdl2::rdl2::Material* self,
                     moonray::shading::TLState* tls,
                     const moonray::shading::State& state);

    const scene_rdl2::rdl2::Material* bsdf() const
    {
        return reinterpret_cast<const scene_rdl2::rdl2::Material*>(mIspc.mBsdf);
    }

    ispc::ND_surface mIspc; // must be the first data member, see MATERIAL_GET_ISPC_CPTR

RDL2_DSO_CLASS_END(ND_surface)

ND_surface::ND_surface(const scene_rdl2::rdl2::SceneClass& sceneClass,
                       const std::string& name) :
    Parent(sceneClass, name)
{
    mShadeFunc = ND_surface::shade;
    mShadeFuncv = (scene_rdl2::rdl2::ShadeFuncv) ispc::ND_surface_getShadeFunc();
    mPresenceFunc = ND_surface::presence;
    mIorFunc = ND_surface::ior;
    mIspc.mBsdf = 0;
}

void
ND_surface::update()
{
    const scene_rdl2::rdl2::SceneObject* bsdf = get(attrBsdf);
    mIspc.mBsdf = bsdf ? reinterpret_cast<intptr_t>(bsdf->asA<scene_rdl2::rdl2::Material>()) : 0;
}

void
ND_surface::shade(const scene_rdl2::rdl2::Material* self,
                  moonray::shading::TLState* tls,
                  const State& state,
                  BsdfBuilder& bsdfBuilder)
{
    const ND_surface* me = static_cast<const ND_surface*>(self);
    const scene_rdl2::rdl2::Material* bsdf = me->bsdf();

    if (me->get(attrThinWalled)) {
        bsdfBuilder.setThinGeo();
    }

    const Color edf = evalColor(me, attrEdf, tls, state);
    const bool emits = !isBlack(edf);
    if (!bsdf && !emits) {
        return;
    }

    if (bsdfBuilder.startBranch(Color(1.f))) {
        if (bsdf) {
            moonray::shading::shade(self, bsdf, tls, state, bsdfBuilder);
        }
        if (emits) {
            bsdfBuilder.addEmission(edf);
        }
    }
    bsdfBuilder.endBranches();
}

float
ND_surface::presence(const scene_rdl2::rdl2::Material* self,
                     moonray::shading::TLState* tls,
                     const moonray::shading::State& state)
{
    const ND_surface* me = static_cast<const ND_surface*>(self);
    return saturate(evalFloat(me, attrOpacity, tls, state));
}

float
ND_surface::ior(const scene_rdl2::rdl2::Material* self,
                moonray::shading::TLState* tls,
                const moonray::shading::State& state)
{
    const ND_surface* me = static_cast<const ND_surface*>(self);
    return me->bsdf() ? moonray::shading::ior(self, me->bsdf(), tls, state) : 1.f;
}
