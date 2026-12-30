// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file TestBsdfBuilderBranchesv.ispc

#include <moonray/rendering/shading/ispc/BsdfBuilder.isph>
#include <moonray/rendering/shading/ispc/BsdfComponent.isph>
#include <moonray/rendering/shading/ispc/Shading.isph>
#include <moonray/rendering/shading/ispc/bsdf/Bsdf.isph>
#include <moonray/rendering/shading/ispc/bsdf/BsdfSlice.isph>
#include <moonray/rendering/shading/ispc/bsdf/Fresnel.isph>
#include <moonray/rendering/shading/ispc/bssrdf/Bssrdf.isph>
#include <moonray/rendering/shading/ispc/bssrdf/VolumeSubsurface.isph>

// Keep in sync with TestBsdfBuilderBranchesv.cc
enum BranchTestOp
{
    BRANCH_TEST_START = 0,
    BRANCH_TEST_NEXT,
    BRANCH_TEST_END,
    BRANCH_TEST_LAMBERT,
    BRANCH_TEST_DIELECTRIC_MIRROR,
    BRANCH_TEST_MIRROR_BSDF,
    BRANCH_TEST_NORMALIZED_DIFFUSION,
    BRANCH_TEST_RANDOM_WALK,
    BRANCH_TEST_EMISSION
};

// Keep in sync with TestBsdfBuilderBranchesv.cc
#define BRANCH_TEST_MAX 16
#define BRANCH_TEST_RESULT_LOBE_COUNT     0
#define BRANCH_TEST_RESULT_LOBE_ALBEDO    1
#define BRANCH_TEST_RESULT_EMISSION       (BRANCH_TEST_RESULT_LOBE_ALBEDO + BRANCH_TEST_MAX)
#define BRANCH_TEST_RESULT_BSSRDF_COUNT   (BRANCH_TEST_RESULT_EMISSION + 1)
#define BRANCH_TEST_RESULT_BSSRDF_SCALE   (BRANCH_TEST_RESULT_BSSRDF_COUNT + 1)
#define BRANCH_TEST_RESULT_BSSRDF_FRESNEL (BRANCH_TEST_RESULT_BSSRDF_SCALE + BRANCH_TEST_MAX)
#define BRANCH_TEST_RESULT_VOLUME         (BRANCH_TEST_RESULT_BSSRDF_FRESNEL + BRANCH_TEST_MAX)
#define BRANCH_TEST_RESULT_VOLUME_SCALE   (BRANCH_TEST_RESULT_VOLUME + 1)
#define BRANCH_TEST_RESULT_SIZE           (BRANCH_TEST_RESULT_VOLUME_SCALE + 1)

export uniform int
branchTestLaneCount()
{
    return programCount;
}

export uniform int
branchTestResultSize()
{
    return BRANCH_TEST_RESULT_SIZE;
}

static void
storeResult(uniform float * uniform results,
            const uniform int field,
            const varying float value)
{
    results[programIndex * BRANCH_TEST_RESULT_SIZE + field] = value;
}

static void
runOp(varying BsdfBuilder& builder,
      const varying State& state,
      const uniform Material * uniform material,
      const uniform int op,
      const uniform int behavior,
      const varying float weight,
      uniform int * uniform branchResults)
{
    const varying Vec3f N = getN(state);
    const varying Color half = Color_ctor(0.5f);
    const varying Color white = Color_ctor(1.f);
    const varying Color weightColor = Color_ctor(weight);
    const varying BsdfBuilderBehavior combine = (varying BsdfBuilderBehavior) behavior;

    switch (op) {
    case BRANCH_TEST_START:
    {
        const varying bool open = BsdfBuilder_startBranch(builder, weightColor);
        branchResults[programIndex] = open ? 1 : 0;
        break;
    }
    case BRANCH_TEST_NEXT:
    {
        const varying bool open = BsdfBuilder_nextBranch(builder, weightColor);
        branchResults[programIndex] = open ? 1 : 0;
        break;
    }
    case BRANCH_TEST_END:
        BsdfBuilder_endBranches(builder);
        break;
    case BRANCH_TEST_LAMBERT:
    {
        varying LambertianBRDF lambert;
        LambertianBRDF_init(lambert, N, half);
        BsdfBuilder_addLambertianBRDF(builder, lambert, weight, combine, 0);
        break;
    }
    case BRANCH_TEST_DIELECTRIC_MIRROR:
    {
        varying MirrorBRDF mirror;
        MirrorBRDF_init(mirror, N, 1.5f);
        BsdfBuilder_addMirrorBRDF(builder, mirror, weight, combine, 0);
        break;
    }
    case BRANCH_TEST_MIRROR_BSDF:
    {
        varying MirrorBSDF glass;
        MirrorBSDF_init(glass, N, 1.5f, white, 0.f, 1.5f, 1.f, 1.f);
        BsdfBuilder_addMirrorBSDF(builder, glass, weight, combine, 0, 0);
        break;
    }
    case BRANCH_TEST_NORMALIZED_DIFFUSION:
    {
        varying NormalizedDiffusion diffusion;
        NormalizedDiffusion_init(diffusion, N, half, white,
                                 material, NULL, 0);
        BsdfBuilder_addNormalizedDiffusion(builder, diffusion, weight, combine, 0);
        break;
    }
    case BRANCH_TEST_RANDOM_WALK:
    {
        varying RandomWalkSubsurface walk;
        RandomWalkSubsurface_init(walk, N, half, white, 0.f, false,
                                  material, NULL, 0);
        BsdfBuilder_addRandomWalkSubsurface(builder, walk, weight, combine, 0);
        break;
    }
    case BRANCH_TEST_EMISSION:
        BsdfBuilder_addEmission(builder, weightColor);
        break;
    }
}

// Runs a list of builder calls with per-lane weights and stores what each
// lane received. weights holds programCount values per op, branchResults
// receives programCount values per op, and results BRANCH_TEST_RESULT_SIZE
// values per lane. The Bssrdfs stay in the arena for the caller to convert.
export void
runBranchTest(uniform ShadingTLState * uniform tls,
#pragma ignore warning(all)
              const varying State * uniform state,
              const uniform intptr_t materialPtr,
              const uniform int numOps,
              const uniform int * uniform ops,
              const uniform int * uniform behaviors,
              const uniform float * uniform weights,
              uniform int * uniform branchResults,
              uniform float * uniform results,
              uniform int * uniform numLobes,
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

    for (uniform int i = 0; i < numOps; ++i) {
        const varying float weight = weights[i * programCount + programIndex];
        runOp(*builder, *state, material, ops[i], behaviors[i], weight,
              branchResults + i * programCount);
    }

    varying BsdfSlice slice;
    BsdfSlice_init(&slice, state->mNg, state->mWo, BSDF_LOBE_TYPE_ALL, true, true,
                   SHADOW_TERMINATOR_FIX_OFF);

    *numLobes = bsdf->mNumLobes;
    varying int laneLobes = 0;
    for (uniform int i = 0; i < BRANCH_TEST_MAX; ++i) {
        storeResult(results, BRANCH_TEST_RESULT_LOBE_ALBEDO + i, 0.f);
    }
    for (uniform int i = 0; i < bsdf->mNumLobes; ++i) {
        const varying BsdfLobe * uniform lobe = bsdf->mLobes[i];
        if (isActive(lobe)) {
            const varying Color albedo = BsdfLobe_albedo(lobe, slice);
            for (uniform int j = 0; j < BRANCH_TEST_MAX; ++j) {
                if (j == laneLobes) {
                    storeResult(results, BRANCH_TEST_RESULT_LOBE_ALBEDO + j, albedo.r);
                }
            }
            ++laneLobes;
        }
    }
    storeResult(results, BRANCH_TEST_RESULT_LOBE_COUNT, (float) laneLobes);
    const varying Color emission = Bsdf_getSelfEmission(bsdf);
    storeResult(results, BRANCH_TEST_RESULT_EMISSION, emission.r);

    *numBssrdfs = bsdf->mNumBssrdfs;
    varying int laneBssrdfs = 0;
    for (uniform int i = 0; i < BRANCH_TEST_MAX; ++i) {
        storeResult(results, BRANCH_TEST_RESULT_BSSRDF_SCALE + i, 0.f);
        storeResult(results, BRANCH_TEST_RESULT_BSSRDF_FRESNEL + i, 0.f);
    }
    for (uniform int i = 0; i < bsdf->mNumBssrdfs; ++i) {
        const varying Bssrdf * uniform bssrdf = bsdf->mBssrdfs[i];
        bssrdfs[i] = (uniform intptr_t) bssrdf;
        if (isActive(bssrdf)) {
            const varying Color scale = Bssrdf_getScale(bssrdf);
            varying float fresnel = 1.f;
            if (isFresnelActive(bssrdf)) {
                const varying Color transmission =
                    Fresnel_eval(Bssrdf_getTransmissionFresnel(bssrdf), 1.f);
                fresnel = transmission.r;
            }
            for (uniform int j = 0; j < BRANCH_TEST_MAX; ++j) {
                if (j == laneBssrdfs) {
                    storeResult(results, BRANCH_TEST_RESULT_BSSRDF_SCALE + j, scale.r);
                    storeResult(results, BRANCH_TEST_RESULT_BSSRDF_FRESNEL + j, fresnel);
                }
            }
            ++laneBssrdfs;
        }
    }
    storeResult(results, BRANCH_TEST_RESULT_BSSRDF_COUNT, (float) laneBssrdfs);

    const varying VolumeSubsurface * uniform volume = bsdf->mVolumeSubsurface;
    const varying bool hasVolume = isActive(volume);
    storeResult(results, BRANCH_TEST_RESULT_VOLUME, hasVolume ? 1.f : 0.f);
    varying float volumeScale = 0.f;
    if (hasVolume) {
        volumeScale = volume->mScale.r;
    }
    storeResult(results, BRANCH_TEST_RESULT_VOLUME_SCALE, volumeScale);
}
