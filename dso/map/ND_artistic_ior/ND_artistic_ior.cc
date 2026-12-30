// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_artistic_ior.cc

#include "attributes.cc"
#include "ND_artistic_ior_ispc_stubs.h"

#include <moonray/rendering/shading/MapApi.h>

#include <algorithm>
#include <cmath>
#include <string>

using namespace scene_rdl2::math;

namespace {

// "Artist Friendly Metallic Fresnel", Gulbrandsen 2014, as MaterialX's
// mx_artistic_ior computes it, for one channel.
void
artisticIor(float reflectivity, float edgeColor, float& ior, float& extinction)
{
    const float r = std::min(std::max(reflectivity, 0.f), 0.99f);
    const float rSqrt = std::sqrt(r);
    const float nMin = (1.f - r) / (1.f + r);
    const float nMax = (1.f + rSqrt) / (1.f - rSqrt);
    ior = nMax * (1.f - edgeColor) + nMin * edgeColor;

    const float np1 = ior + 1.f;
    const float nm1 = ior - 1.f;
    const float k2 = (np1 * np1 * r - nm1 * nm1) / (1.f - r);
    extinction = std::sqrt(std::max(k2, 0.f));
}

} // end anonymous namespace

RDL2_DSO_CLASS_BEGIN(ND_artistic_ior, scene_rdl2::rdl2::Map)

public:
    ND_artistic_ior(const scene_rdl2::rdl2::SceneClass& sceneClass, const std::string& name);

private:
    static void sample(const scene_rdl2::rdl2::Map* self, moonray::shading::TLState* tls,
                       const moonray::shading::State& state, Color* sample);

RDL2_DSO_CLASS_END(ND_artistic_ior)

ND_artistic_ior::ND_artistic_ior(const scene_rdl2::rdl2::SceneClass& sceneClass,
                                 const std::string& name) :
    Parent(sceneClass, name)
{
    mSampleFunc = ND_artistic_ior::sample;
    mSampleFuncv = (scene_rdl2::rdl2::SampleFuncv) ispc::ND_artistic_ior_getSampleFunc();
}

void
ND_artistic_ior::sample(const scene_rdl2::rdl2::Map* self, moonray::shading::TLState* tls,
                        const moonray::shading::State& state, Color* sample)
{
    const ND_artistic_ior* me = static_cast<const ND_artistic_ior*>(self);

    const Color reflectivity = evalColor(me, attrReflectivity, tls, state);
    const Color edgeColor = evalColor(me, attrEdgeColor, tls, state);
    const bool extinction = me->get(attrOutput) == 1;

    Color ior;
    Color k;
    for (int c = 0; c < 3; ++c) {
        artisticIor(reflectivity[c], edgeColor[c], ior[c], k[c]);
    }
    *sample = extinction ? k : ior;
}
