// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file TestClosureLeavesv.ispc

#include <moonray/rendering/shading/ispc/BsdfBuilder.isph>
#include <moonray/rendering/shading/ispc/EvalShader.isph>
#include <moonray/rendering/shading/ispc/Shading.isph>
#include <moonray/rendering/shading/ispc/bsdf/Bsdf.isph>
#include <moonray/rendering/shading/ispc/bsdf/BsdfSlice.isph>
#include <moonray/rendering/shading/ispc/bsdf/Fresnel.isph>

// Keep in sync with TestClosureLeaves.cc
#define LEAF_TEST_MAX 4
#define LEAF_TEST_RESULT_LOBE_COUNT 0
#define LEAF_TEST_RESULT_LOBES      1
#define LEAF_TEST_LOBE_TYPE         0
#define LEAF_TEST_LOBE_SCALE        1
#define LEAF_TEST_LOBE_ALBEDO       4
#define LEAF_TEST_LOBE_FRESNEL      7
#define LEAF_TEST_LOBE_NORMAL       8
#define LEAF_TEST_LOBE_EVAL         11
#define LEAF_TEST_LOBE_SIZE         12
#define LEAF_TEST_RESULT_SIZE       (LEAF_TEST_RESULT_LOBES + LEAF_TEST_MAX * LEAF_TEST_LOBE_SIZE)

export uniform int
leafTestLaneCount()
{
    return programCount;
}

export uniform int
leafTestResultSize()
{
    return LEAF_TEST_RESULT_SIZE;
}

static void
storeResult(uniform float * uniform results,
            const uniform int field,
            const varying float value)
{
    results[programIndex * LEAF_TEST_RESULT_SIZE + field] = value;
}

static void
storeLobeResult(uniform float * uniform results,
                const varying int lobeIndex,
                const uniform int field,
                const varying float value)
{
    for (uniform int j = 0; j < LEAF_TEST_MAX; ++j) {
        if (j == lobeIndex) {
            storeResult(results, LEAF_TEST_RESULT_LOBES + j * LEAF_TEST_LOBE_SIZE + field, value);
        }
    }
}

// Shades the material on every lane and stores, per lane and for each lobe
// active on that lane in order: its type, scale, albedo, Fresnel at normal
// incidence, normal, and its value for light arriving along the view direction.
export void
runLeafTest(uniform ShadingTLState * uniform tls,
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

    for (uniform int i = 0; i < LEAF_TEST_RESULT_SIZE; ++i) {
        storeResult(results, i, 0.f);
    }
    varying int laneLobes = 0;
    for (uniform int i = 0; i < bsdf->mNumLobes; ++i) {
        const varying BsdfLobe * uniform lobe = bsdf->mLobes[i];
        if (isActive(lobe)) {
            const varying Color scale = BsdfLobe_getScale(lobe);
            const varying Color albedo = BsdfLobe_albedo(lobe, slice);
            const varying Fresnel * uniform fresnel = BsdfLobe_getFresnel(lobe);
            varying float fresnelValue = 1.f;
            if (fresnel != NULL) {
                const varying Color f = Fresnel_eval(fresnel, 1.f);
                fresnelValue = f.r;
            }
            varying float normal[3] = { 0.f, 0.f, 0.f };
            BsdfLobe_getProperty(lobe, BSDF_LOBE_PROPERTY_NORMAL, normal);
            varying float pdf;
            const varying Color value = BsdfLobe_eval(lobe, slice, state->mWo, &pdf);

            storeLobeResult(results, laneLobes, LEAF_TEST_LOBE_TYPE,
                            (float) BsdfLobe_getType(lobe));
            storeLobeResult(results, laneLobes, LEAF_TEST_LOBE_SCALE + 0, scale.r);
            storeLobeResult(results, laneLobes, LEAF_TEST_LOBE_SCALE + 1, scale.g);
            storeLobeResult(results, laneLobes, LEAF_TEST_LOBE_SCALE + 2, scale.b);
            storeLobeResult(results, laneLobes, LEAF_TEST_LOBE_ALBEDO + 0, albedo.r);
            storeLobeResult(results, laneLobes, LEAF_TEST_LOBE_ALBEDO + 1, albedo.g);
            storeLobeResult(results, laneLobes, LEAF_TEST_LOBE_ALBEDO + 2, albedo.b);
            storeLobeResult(results, laneLobes, LEAF_TEST_LOBE_FRESNEL, fresnelValue);
            storeLobeResult(results, laneLobes, LEAF_TEST_LOBE_NORMAL + 0, normal[0]);
            storeLobeResult(results, laneLobes, LEAF_TEST_LOBE_NORMAL + 1, normal[1]);
            storeLobeResult(results, laneLobes, LEAF_TEST_LOBE_NORMAL + 2, normal[2]);
            storeLobeResult(results, laneLobes, LEAF_TEST_LOBE_EVAL, value.r);
            ++laneLobes;
        }
    }
    storeResult(results, LEAF_TEST_RESULT_LOBE_COUNT, (float) laneLobes);
}
