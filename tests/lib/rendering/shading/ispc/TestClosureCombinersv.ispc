// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file TestClosureCombinersv.ispc

#include <moonray/rendering/shading/ispc/BsdfBuilder.isph>
#include <moonray/rendering/shading/ispc/EvalShader.isph>
#include <moonray/rendering/shading/ispc/Shading.isph>
#include <moonray/rendering/shading/ispc/bsdf/Bsdf.isph>
#include <moonray/rendering/shading/ispc/bsdf/BsdfSlice.isph>

// Keep in sync with TestClosureCombiners.cc
#define COMBINER_TEST_MAX 8
#define COMBINER_TEST_RESULT_LOBE_COUNT 0
#define COMBINER_TEST_RESULT_SCALE      1
#define COMBINER_TEST_RESULT_ALBEDO     (COMBINER_TEST_RESULT_SCALE + 3 * COMBINER_TEST_MAX)
#define COMBINER_TEST_RESULT_EMISSION   (COMBINER_TEST_RESULT_ALBEDO + COMBINER_TEST_MAX)
#define COMBINER_TEST_RESULT_SIZE       (COMBINER_TEST_RESULT_EMISSION + 3)

export uniform int
combinerTestLaneCount()
{
    return programCount;
}

export uniform int
combinerTestResultSize()
{
    return COMBINER_TEST_RESULT_SIZE;
}

static void
storeResult(uniform float * uniform results,
            const uniform int field,
            const varying float value)
{
    results[programIndex * COMBINER_TEST_RESULT_SIZE + field] = value;
}

// Shades the material on every lane and stores, per lane, the scale and
// albedo of each lobe active on that lane, in order, and the self emission.
export void
runCombinerTest(uniform ShadingTLState * uniform tls,
#pragma ignore warning(all)
                const varying State * uniform state,
                const uniform intptr_t materialPtr,
                uniform float * uniform results)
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

    varying BsdfSlice slice;
    BsdfSlice_init(&slice, state->mNg, state->mWo, BSDF_LOBE_TYPE_ALL, true, true,
                   SHADOW_TERMINATOR_FIX_OFF);

    for (uniform int i = 0; i < COMBINER_TEST_RESULT_SIZE; ++i) {
        storeResult(results, i, 0.f);
    }
    varying int laneLobes = 0;
    for (uniform int i = 0; i < bsdf->mNumLobes; ++i) {
        const varying BsdfLobe * uniform lobe = bsdf->mLobes[i];
        if (isActive(lobe)) {
            const varying Color scale = BsdfLobe_getScale(lobe);
            const varying Color albedo = BsdfLobe_albedo(lobe, slice);
            for (uniform int j = 0; j < COMBINER_TEST_MAX; ++j) {
                if (j == laneLobes) {
                    storeResult(results, COMBINER_TEST_RESULT_SCALE + 3 * j + 0, scale.r);
                    storeResult(results, COMBINER_TEST_RESULT_SCALE + 3 * j + 1, scale.g);
                    storeResult(results, COMBINER_TEST_RESULT_SCALE + 3 * j + 2, scale.b);
                    storeResult(results, COMBINER_TEST_RESULT_ALBEDO + j, albedo.r);
                }
            }
            ++laneLobes;
        }
    }
    storeResult(results, COMBINER_TEST_RESULT_LOBE_COUNT, (float) laneLobes);
    const varying Color emission = Bsdf_getSelfEmission(bsdf);
    storeResult(results, COMBINER_TEST_RESULT_EMISSION + 0, emission.r);
    storeResult(results, COMBINER_TEST_RESULT_EMISSION + 1, emission.g);
    storeResult(results, COMBINER_TEST_RESULT_EMISSION + 2, emission.b);
}
