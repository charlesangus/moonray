// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_mix_surfaceshader.cc

#include "attributes.cc"
#include "ND_mix_surfaceshader_ispc_stubs.h"

#include <moonray/rendering/shading/EvalShader.h>
#include <moonray/rendering/shading/Intersection.h>
#include <moonray/rendering/shading/MaterialApi.h>
#include <moonray/rendering/shading/ispc/Shadingv.h>

#include <cstdint>
#include <string>

using namespace scene_rdl2::math;
using namespace moonray::shading;

RDL2_DSO_CLASS_BEGIN(ND_mix_surfaceshader, scene_rdl2::rdl2::Material)

public:
    ND_mix_surfaceshader(const scene_rdl2::rdl2::SceneClass& sceneClass, const std::string& name);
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

    const scene_rdl2::rdl2::Material* fg() const
    {
        return reinterpret_cast<const scene_rdl2::rdl2::Material*>(mIspc.mFg);
    }
    const scene_rdl2::rdl2::Material* bg() const
    {
        return reinterpret_cast<const scene_rdl2::rdl2::Material*>(mIspc.mBg);
    }

    ispc::ND_mix_surfaceshader mIspc; // must be the first data member, see MATERIAL_GET_ISPC_CPTR

RDL2_DSO_CLASS_END(ND_mix_surfaceshader)

namespace {

intptr_t
materialPtr(const scene_rdl2::rdl2::SceneObject* object)
{
    return object ? reinterpret_cast<intptr_t>(object->asA<scene_rdl2::rdl2::Material>()) : 0;
}

// MaterialX's unconnected surfaceshader is black and opaque, so a missing
// side keeps its share of the mix and full presence but adds no lobes.
float
childPresence(const scene_rdl2::rdl2::Material* parent,
              const scene_rdl2::rdl2::Material* child,
              moonray::shading::TLState* tls,
              const State& state)
{
    return child ? saturate(moonray::shading::presence(parent, child, tls, state)) : 1.f;
}

} // namespace

// Material presence has no vector entry point, so the vector shade gathers
// each active lane back into an Intersection and asks the scalar path.
extern "C" void
ND_mix_surfaceshader_presencev(const scene_rdl2::rdl2::Material* parent,
                               const scene_rdl2::rdl2::Material* child,
                               moonray::shading::TLState* tls,
                               const moonray::shading::Statev* statev,
                               int laneMask,
                               float* result)
{
    MNRY_STATIC_ASSERT(sizeof(moonray::shading::Statev) == sizeof(Intersection) * VLEN);
    MNRY_STATIC_ASSERT(sizeof(Intersection) % sizeof(uint32_t) == 0);
    const uint32_t* src = reinterpret_cast<const uint32_t*>(statev);
    const size_t words = sizeof(Intersection) / sizeof(uint32_t);
    for (int lane = 0; lane < VLEN; ++lane) {
        result[lane] = 1.f;
        if (!child || !(laneMask & (1 << lane))) {
            continue;
        }
        Intersection isect;
        uint32_t* dst = reinterpret_cast<uint32_t*>(&isect);
        for (size_t w = 0; w < words; ++w) {
            dst[w] = src[w * VLEN + lane];
        }
        result[lane] = childPresence(parent, child, tls, State(&isect));
    }
}

ND_mix_surfaceshader::ND_mix_surfaceshader(const scene_rdl2::rdl2::SceneClass& sceneClass,
                                           const std::string& name) :
    Parent(sceneClass, name)
{
    mShadeFunc = ND_mix_surfaceshader::shade;
    mShadeFuncv = (scene_rdl2::rdl2::ShadeFuncv) ispc::ND_mix_surfaceshader_getShadeFunc();
    mPresenceFunc = ND_mix_surfaceshader::presence;
    mIorFunc = ND_mix_surfaceshader::ior;
    mIspc.mFg = 0;
    mIspc.mBg = 0;
}

void
ND_mix_surfaceshader::update()
{
    mIspc.mFg = materialPtr(get(attrFg));
    mIspc.mBg = materialPtr(get(attrBg));
}

void
ND_mix_surfaceshader::shade(const scene_rdl2::rdl2::Material* self,
                            moonray::shading::TLState* tls,
                            const State& state,
                            BsdfBuilder& bsdfBuilder)
{
    const ND_mix_surfaceshader* me = static_cast<const ND_mix_surfaceshader*>(self);
    const scene_rdl2::rdl2::Material* fg = me->fg();
    const scene_rdl2::rdl2::Material* bg = me->bg();
    if (!fg && !bg) {
        return;
    }

    // The renderer applies only this material's presence, so the lobes are
    // conditioned on a hit: each side is weighted by its share of presence.
    const float mix = saturate(evalFloat(me, attrMix, tls, state));
    const float bgShare = (1.f - mix) * childPresence(self, bg, tls, state);
    const float fgShare = mix * childPresence(self, fg, tls, state);
    const float total = bgShare + fgShare;
    if (total <= 0.f) {
        return;
    }

    if (bsdfBuilder.startBranch(Color(bgShare / total)) && bg) {
        moonray::shading::shade(self, bg, tls, state, bsdfBuilder);
    }
    if (bsdfBuilder.nextBranch(Color(fgShare / total)) && fg) {
        moonray::shading::shade(self, fg, tls, state, bsdfBuilder);
    }
    bsdfBuilder.endBranches();
}

float
ND_mix_surfaceshader::presence(const scene_rdl2::rdl2::Material* self,
                               moonray::shading::TLState* tls,
                               const moonray::shading::State& state)
{
    const ND_mix_surfaceshader* me = static_cast<const ND_mix_surfaceshader*>(self);
    const float mix = saturate(evalFloat(me, attrMix, tls, state));
    return (1.f - mix) * childPresence(self, me->bg(), tls, state) +
           mix * childPresence(self, me->fg(), tls, state);
}

float
ND_mix_surfaceshader::ior(const scene_rdl2::rdl2::Material* self,
                          moonray::shading::TLState* tls,
                          const moonray::shading::State& state)
{
    const ND_mix_surfaceshader* me = static_cast<const ND_mix_surfaceshader*>(self);
    const float mix = saturate(evalFloat(me, attrMix, tls, state));
    const scene_rdl2::rdl2::Material* child = mix >= 0.5f ? me->fg() : me->bg();
    if (!child) {
        child = me->fg() ? me->fg() : me->bg();
    }
    return child ? moonray::shading::ior(self, child, tls, state) : 1.f;
}
