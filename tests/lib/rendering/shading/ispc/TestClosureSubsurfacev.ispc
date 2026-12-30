// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file TestClosureSubsurfacev.ispc

#include <moonray/rendering/shading/ispc/BsdfBuilder.isph>
#include <moonray/rendering/shading/ispc/EvalShader.isph>
#include <moonray/rendering/shading/ispc/Shading.isph>
#include <moonray/rendering/shading/ispc/bsdf/Bsdf.isph>
#include <moonray/rendering/shading/ispc/bssrdf/Bssrdf.isph>

// Keep in sync with TestClosureSubsurface.cc
#define SUBSURFACE_TEST_MAX 4

export uniform int
subsurfaceTestLaneCount()
{
    return programCount;
}

export uniform int
subsurfaceTestMax()
{
    return SUBSURFACE_TEST_MAX;
}

// Shades the material on every lane and stores each lane's active lobe count
// and the vector Bssrdfs, which stay in the arena for the caller to convert
// lane by lane as the integrator does.
export void
runSubsurfaceTest(uniform ShadingTLState * uniform tls,
#pragma ignore warning(all)
                  const varying State * uniform state,
                  const uniform intptr_t materialPtr,
                  uniform int * uniform laneLobes,
                  uniform int * uniform numBssrdfs,
                  uniform intptr_t * uniform bssrdfs)
{
    const uniform Material * uniform material = (const uniform Material * uniform) materialPtr;

    varying Bsdf * uniform bsdf = (varying Bsdf * uniform)
        Arena_alloc(tls->mArena, sizeof(varying Bsdf));
    Bsdf_init(bsdf);
    varying BsdfBuilder * uniform builder = (varying BsdfBuilder * uniform)
        Arena_alloc(tls->mArena, sizeof(varying BsdfBuilder));
    BsdfBuilder_init(*builder, *bsdf, *tls, *state,
                     (const uniform SceneObject * uniform) materialPtr);

    shadeMaterial(material, tls, 1, state, builder);

    varying int lobes = 0;
    for (uniform int i = 0; i < bsdf->mNumLobes; ++i) {
        if (isActive(bsdf->mLobes[i])) {
            ++lobes;
        }
    }
    laneLobes[programIndex] = lobes;

    *numBssrdfs = bsdf->mNumBssrdfs;
    for (uniform int i = 0; i < bsdf->mNumBssrdfs && i < SUBSURFACE_TEST_MAX; ++i) {
        bssrdfs[i] = (uniform intptr_t) bsdf->mBssrdfs[i];
    }
}
