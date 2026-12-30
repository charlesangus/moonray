// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_layer_bsdf.cc

#include "attributes.cc"
#include "ND_layer_bsdf_ispc_stubs.h"

#include <moonray/rendering/shading/EvalShader.h>
#include <moonray/rendering/shading/MaterialApi.h>

#include <string>

using namespace scene_rdl2::math;
using namespace moonray::shading;

RDL2_DSO_CLASS_BEGIN(ND_layer_bsdf, scene_rdl2::rdl2::Material)

public:
    ND_layer_bsdf(const scene_rdl2::rdl2::SceneClass& sceneClass, const std::string& name);
    void update() override;

private:
    static void shade(const scene_rdl2::rdl2::Material* self,
                      moonray::shading::TLState* tls,
                      const State& state,
                      BsdfBuilder& bsdfBuilder);

    static float ior(const scene_rdl2::rdl2::Material* self,
                     moonray::shading::TLState* tls,
                     const moonray::shading::State& state);

    const scene_rdl2::rdl2::Material* top() const
    {
        return reinterpret_cast<const scene_rdl2::rdl2::Material*>(mIspc.mTop);
    }
    const scene_rdl2::rdl2::Material* base() const
    {
        return reinterpret_cast<const scene_rdl2::rdl2::Material*>(mIspc.mBase);
    }

    ispc::ND_layer_bsdf mIspc; // must be the first data member, see MATERIAL_GET_ISPC_CPTR

RDL2_DSO_CLASS_END(ND_layer_bsdf)

namespace {

intptr_t
materialPtr(const scene_rdl2::rdl2::SceneObject* object)
{
    return object ? reinterpret_cast<intptr_t>(object->asA<scene_rdl2::rdl2::Material>()) : 0;
}

} // namespace

ND_layer_bsdf::ND_layer_bsdf(const scene_rdl2::rdl2::SceneClass& sceneClass,
                             const std::string& name) :
    Parent(sceneClass, name)
{
    mShadeFunc = ND_layer_bsdf::shade;
    mShadeFuncv = (scene_rdl2::rdl2::ShadeFuncv) ispc::ND_layer_bsdf_getShadeFunc();
    mIorFunc = ND_layer_bsdf::ior;
    mIspc.mTop = 0;
    mIspc.mBase = 0;
}

void
ND_layer_bsdf::update()
{
    mIspc.mTop = materialPtr(get(attrTop));
    mIspc.mBase = materialPtr(get(attrBase));
}

void
ND_layer_bsdf::shade(const scene_rdl2::rdl2::Material* self,
                     moonray::shading::TLState* tls,
                     const State& state,
                     BsdfBuilder& bsdfBuilder)
{
    const ND_layer_bsdf* me = static_cast<const ND_layer_bsdf*>(self);
    const scene_rdl2::rdl2::Material* top = me->top();
    const scene_rdl2::rdl2::Material* base = me->base();
    if (!top && !base) {
        return;
    }

    // The branch keeps the top's attenuation from reaching lobes that a
    // parent adds after this layer; the parent sees the pair's transmittance.
    if (bsdfBuilder.startBranch(Color(1.f))) {
        if (top) {
            moonray::shading::shade(self, top, tls, state, bsdfBuilder);
        }
        if (base) {
            moonray::shading::shade(self, base, tls, state, bsdfBuilder);
        }
    }
    bsdfBuilder.endBranches();
}

float
ND_layer_bsdf::ior(const scene_rdl2::rdl2::Material* self,
                   moonray::shading::TLState* tls,
                   const moonray::shading::State& state)
{
    // The base bounds the interior, so its medium is the one a ray enters.
    const ND_layer_bsdf* me = static_cast<const ND_layer_bsdf*>(self);
    const scene_rdl2::rdl2::Material* child = me->base() ? me->base() : me->top();
    return child ? moonray::shading::ior(self, child, tls, state) : 1.f;
}
