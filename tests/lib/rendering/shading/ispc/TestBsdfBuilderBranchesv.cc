// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file TestBsdfBuilderBranchesv.cc

#include "TestBsdfBuilderBranchesv.h"
#include "TestBsdfBuilderBranchesv_ispc_stubs.h"

#include <moonray/rendering/mcrt_common/ThreadLocalState.h>
#include <moonray/rendering/shading/BsdfBuilder.h>
#include <moonray/rendering/shading/BsdfComponent.h>
#include <moonray/rendering/shading/Intersection.h>
#include <moonray/rendering/shading/ShadingTLState.h>
#include <moonray/rendering/shading/State.h>
#include <moonray/rendering/shading/bsdf/Bsdf.h>
#include <moonray/rendering/shading/bsdf/BsdfSlice.h>
#include <moonray/rendering/shading/bsdf/Fresnel.h>
#include <moonray/rendering/shading/bssrdf/Bssrdf.h>
#include <moonray/rendering/shading/bssrdf/VolumeSubsurface.h>
#include <moonray/rendering/shading/ispc/Shadingv.h>

#include <scene_rdl2/common/math/Color.h>
#include <scene_rdl2/render/util/Memory.h>
#include <scene_rdl2/scene/rdl2/rdl2.h>

#include <algorithm>
#include <cstring>
#include <functional>
#include <vector>

using namespace moonray;
using namespace moonray::shading;
using moonray::shading::unittest::TestBsdfBuilderBranchesv;
using scene_rdl2::math::Color;
using scene_rdl2::math::Vec3f;

namespace {

const float sTolerance = 1e-5f;
const float sFresnelTolerance = 1e-4f;
const Vec3f sN(0.f, 0.f, 1.f);
const int sMaxLobes = static_cast<int>(Bsdf::maxLobes);

// Normal-incidence reflectance of a 1.0 / 1.5 interface.
const float sF0 = 0.04f;

// Keep in sync with TestBsdfBuilderBranchesv.ispc
enum Op
{
    START = 0,
    NEXT,
    END,
    LAMBERT,
    DIELECTRIC_MIRROR,
    MIRROR_BSDF,
    NORMALIZED_DIFFUSION,
    RANDOM_WALK,
    EMISSION
};

const int sResultMax = 16;
const int sResultLobeCount = 0;
const int sResultLobeAlbedo = 1;
const int sResultEmission = sResultLobeAlbedo + sResultMax;
const int sResultBssrdfCount = sResultEmission + 1;
const int sResultBssrdfScale = sResultBssrdfCount + 1;
const int sResultBssrdfFresnel = sResultBssrdfScale + sResultMax;
const int sResultVolume = sResultBssrdfFresnel + sResultMax;
const int sResultVolumeScale = sResultVolume + 1;
const int sResultSize = sResultVolumeScale + 1;

const int sPhysical = ispc::BSDFBUILDER_PHYSICAL;
const int sAdditive = ispc::BSDFBUILDER_ADDITIVE;

struct Step
{
    int mOp;
    int mBehavior;
    float mWeight[VLEN];
};

typedef std::vector<Step> Program;

Step
step(int op, float weight = 1.f, int behavior = sPhysical)
{
    Step s;
    s.mOp = op;
    s.mBehavior = behavior;
    for (int lane = 0; lane < static_cast<int>(VLEN); ++lane) {
        s.mWeight[lane] = weight;
    }
    return s;
}

Step
laneStep(int op, const std::function<float(int)>& weight, int behavior = sPhysical)
{
    Step s = step(op, 0.f, behavior);
    for (int lane = 0; lane < static_cast<int>(VLEN); ++lane) {
        s.mWeight[lane] = weight(lane);
    }
    return s;
}

float
laneFraction(int lane)
{
    return static_cast<float>(lane) / static_cast<float>(VLEN - 1);
}

// What one lane of the builder produced, with the lobes and Bssrdfs that
// are active on that lane listed in order.
struct LaneResult
{
    std::vector<float> mLobeAlbedo;
    float mEmission = 0.f;
    std::vector<float> mBssrdfScale;
    std::vector<float> mBssrdfFresnel;
    bool mHasVolume = false;
    float mVolumeScale = 0.f;
    std::vector<int> mBranchOpen;
};

struct VectorResult
{
    LaneResult mLanes[VLEN];
    int mLobeCount = 0;
    int mBssrdfCount = 0;
    int64_t mBssrdfs[sResultMax];
};

class Fixture
{
public:
    Fixture() :
        mTls(MNRY_VERIFY(mcrt_common::getFrameUpdateTLS()->mShadingTls.get())),
        mArena(mTls->mArena),
        mMark(mArena->getPtr())
    {
        mCtx.setDsoPath(mCtx.getDsoPath() + ":" + RDL2DSO_PATH + ":dso/material");
        mMaterial = mCtx.createSceneObject("UsdPreviewSurface", "/branchesv")
                        ->asA<scene_rdl2::rdl2::Material>();
        mMaterial->applyUpdates();

        mIntersection = mArena->allocWithCtor<Intersection>(CACHE_LINE_SIZE);
        mIntersection->setN(sN);
        mIntersection->setNg(sN);
        mIntersection->setWo(sN);
        mIntersection->setMediumIor(1.f);
        mIntersection->setIsEntering(true);
        mIntersection->setIsSubsurfaceAllowed(true);

        // The renderer fills a Statev by transposing 32-bit words of
        // Intersections, see convertAOSIntersectionsToSOA().
        MNRY_STATIC_ASSERT(sizeof(Statev) == sizeof(Intersection) * VLEN);
        MNRY_STATIC_ASSERT(sizeof(Intersection) % sizeof(uint32_t) == 0);
        mStatev = mArena->alloc<Statev>(CACHE_LINE_SIZE);
        const uint32_t* src = reinterpret_cast<const uint32_t*>(mIntersection);
        uint32_t* dst = reinterpret_cast<uint32_t*>(mStatev);
        const size_t words = sizeof(Intersection) / sizeof(uint32_t);
        for (size_t w = 0; w < words; ++w) {
            for (size_t lane = 0; lane < VLEN; ++lane) {
                dst[w * VLEN + lane] = src[w];
            }
        }
    }

    ~Fixture()
    {
        mArena->setPtr(mMark);
    }

    const scene_rdl2::rdl2::Material* material() const { return mMaterial; }
    scene_rdl2::alloc::Arena* arena() { return mArena; }

    int logCount() const
    {
        return scene_rdl2::rdl2::Shader::getLogEventRegistry().getCount(
            mMaterial, mMaterial->getExceededMaxLobesLogEvent());
    }

    VectorResult runVector(const Program& program)
    {
        CPPUNIT_ASSERT_EQUAL(static_cast<int>(VLEN), ispc::branchTestLaneCount());
        CPPUNIT_ASSERT_EQUAL(sResultSize, ispc::branchTestResultSize());

        const int numOps = static_cast<int>(program.size());
        std::vector<int> ops(numOps);
        std::vector<int> behaviors(numOps);
        // The ISPC code is built with --opt=force-aligned-memory, so the
        // buffers it reads or writes a whole lane vector of at a time must
        // be aligned to the vector width, which malloc does not promise.
        float* weights = mArena->allocArray<float>(numOps * VLEN, CACHE_LINE_SIZE);
        int* branchResults = mArena->allocArray<int>(numOps * VLEN, CACHE_LINE_SIZE);
        for (int i = 0; i < numOps; ++i) {
            ops[i] = program[i].mOp;
            behaviors[i] = program[i].mBehavior;
            for (size_t lane = 0; lane < VLEN; ++lane) {
                weights[i * VLEN + lane] = program[i].mWeight[lane];
                branchResults[i * VLEN + lane] = -1;
            }
        }
        float* results = mArena->allocArray<float>(sResultSize * VLEN, CACHE_LINE_SIZE);
        std::fill(results, results + sResultSize * VLEN, 0.f);

        VectorResult result;
        ispc::runBranchTest(reinterpret_cast<ispc::ShadingTLState*>(mTls),
                            mStatev,
                            reinterpret_cast<int64_t>(mMaterial),
                            numOps, ops.data(), behaviors.data(), weights,
                            branchResults, results,
                            &result.mLobeCount, &result.mBssrdfCount, result.mBssrdfs);

        for (size_t lane = 0; lane < VLEN; ++lane) {
            const float* r = results + lane * sResultSize;
            LaneResult& out = result.mLanes[lane];
            const int lobes = static_cast<int>(r[sResultLobeCount]);
            for (int i = 0; i < lobes; ++i) {
                out.mLobeAlbedo.push_back(r[sResultLobeAlbedo + i]);
            }
            out.mEmission = r[sResultEmission];
            const int bssrdfs = static_cast<int>(r[sResultBssrdfCount]);
            for (int i = 0; i < bssrdfs; ++i) {
                out.mBssrdfScale.push_back(r[sResultBssrdfScale + i]);
                out.mBssrdfFresnel.push_back(r[sResultBssrdfFresnel + i]);
            }
            out.mHasVolume = r[sResultVolume] != 0.f;
            out.mVolumeScale = r[sResultVolumeScale];
            for (int i = 0; i < numOps; ++i) {
                if (ops[i] == START || ops[i] == NEXT) {
                    out.mBranchOpen.push_back(branchResults[i * VLEN + lane]);
                }
            }
        }
        return result;
    }

    LaneResult runScalar(const Program& program, int lane)
    {
        State* state = mArena->allocWithArgs<State>(mIntersection);
        Bsdf* bsdf = mArena->allocWithCtor<Bsdf>();
        BsdfBuilder* builder = mArena->allocWithArgs<BsdfBuilder>(*bsdf, mTls, *state, mMaterial);

        LaneResult out;
        for (const Step& s : program) {
            const float weight = s.mWeight[lane];
            const ispc::BsdfBuilderBehavior behavior =
                static_cast<ispc::BsdfBuilderBehavior>(s.mBehavior);
            switch (s.mOp) {
            case START:
                out.mBranchOpen.push_back(builder->startBranch(Color(weight)) ? 1 : 0);
                break;
            case NEXT:
                out.mBranchOpen.push_back(builder->nextBranch(Color(weight)) ? 1 : 0);
                break;
            case END:
                builder->endBranches();
                break;
            case LAMBERT:
                builder->addLambertianBRDF(LambertianBRDF(sN, Color(0.5f)), weight, behavior, 0);
                break;
            case DIELECTRIC_MIRROR:
                builder->addMirrorBRDF(MirrorBRDF(sN, 1.5f), weight, behavior, 0);
                break;
            case MIRROR_BSDF:
                builder->addMirrorBSDF(MirrorBSDF(sN, 1.5f, Color(1.f), 0.f, 1.5f, 1.f, 1.f),
                                       weight, behavior, 0, 0);
                break;
            case NORMALIZED_DIFFUSION:
                builder->addNormalizedDiffusion(
                    NormalizedDiffusion(sN, Color(0.5f), Color(1.f), mMaterial, nullptr, nullptr),
                    weight, behavior, 0);
                break;
            case RANDOM_WALK:
                builder->addRandomWalkSubsurface(
                    RandomWalkSubsurface(sN, Color(0.5f), Color(1.f), 0.f, false,
                                         mMaterial, nullptr, nullptr),
                    weight, behavior, 0);
                break;
            case EMISSION:
                builder->addEmission(Color(weight));
                break;
            }
        }

        const BsdfSlice slice(sN, sN, true, true, ispc::SHADOW_TERMINATOR_FIX_OFF);
        for (int i = 0; i < bsdf->getLobeCount(); ++i) {
            out.mLobeAlbedo.push_back(bsdf->getLobe(i)->albedo(slice).r);
        }
        out.mEmission = bsdf->getSelfEmission().r;
        for (int i = 0; i < bsdf->getBssrdfCount(); ++i) {
            const Bssrdf* bssrdf = bsdf->getBssrdf(i);
            out.mBssrdfScale.push_back(bssrdf->getScale().r);
            const Fresnel* fresnel = bssrdf->getTransmissionFresnel();
            out.mBssrdfFresnel.push_back(fresnel ? fresnel->eval(1.f).r : 1.f);
        }
        const VolumeSubsurface* volume = bsdf->getVolumeSubsurface();
        out.mHasVolume = volume != nullptr;
        out.mVolumeScale = volume ? volume->getScale().r : 0.f;
        return out;
    }

    // Converts each vector Bssrdf to its scalar form per lane, which runs
    // the vector-to-scalar Fresnel conversion, and checks it against the
    // vector evaluation.
    void checkBssrdfConversion(const VectorResult& vector)
    {
        for (size_t lane = 0; lane < VLEN; ++lane) {
            int active = 0;
            for (int i = 0; i < vector.mBssrdfCount; ++i) {
                const Bssrdfv* bssrdfv = reinterpret_cast<const Bssrdfv*>(vector.mBssrdfs[i]);
                if (!(bssrdfv->mMask & (1 << lane))) {
                    continue;
                }
                const Bssrdf* bssrdf = createBSSRDF(mArena, bssrdfv, static_cast<int>(lane));
                CPPUNIT_ASSERT(bssrdf != nullptr);
                const Fresnel* fresnel = bssrdf->getTransmissionFresnel();
                const float converted = fresnel ? fresnel->eval(1.f).r : 1.f;
                CPPUNIT_ASSERT_DOUBLES_EQUAL(vector.mLanes[lane].mBssrdfFresnel[active],
                                             converted, sFresnelTolerance);
                ++active;
            }
        }
    }

private:
    shading::TLState* mTls;
    scene_rdl2::alloc::Arena* mArena;
    uint8_t* mMark;
    scene_rdl2::rdl2::SceneContext mCtx;
    scene_rdl2::rdl2::Material* mMaterial;
    Intersection* mIntersection;
    Statev* mStatev;
};

void
checkLane(const LaneResult& expected, const LaneResult& actual)
{
    CPPUNIT_ASSERT_EQUAL(expected.mBranchOpen.size(), actual.mBranchOpen.size());
    for (size_t i = 0; i < expected.mBranchOpen.size(); ++i) {
        CPPUNIT_ASSERT_EQUAL(expected.mBranchOpen[i], actual.mBranchOpen[i]);
    }
    CPPUNIT_ASSERT_EQUAL(expected.mLobeAlbedo.size(), actual.mLobeAlbedo.size());
    for (size_t i = 0; i < expected.mLobeAlbedo.size(); ++i) {
        CPPUNIT_ASSERT_DOUBLES_EQUAL(expected.mLobeAlbedo[i], actual.mLobeAlbedo[i],
                                     sFresnelTolerance);
    }
    CPPUNIT_ASSERT_DOUBLES_EQUAL(expected.mEmission, actual.mEmission, sTolerance);
    CPPUNIT_ASSERT_EQUAL(expected.mBssrdfScale.size(), actual.mBssrdfScale.size());
    for (size_t i = 0; i < expected.mBssrdfScale.size(); ++i) {
        CPPUNIT_ASSERT_DOUBLES_EQUAL(expected.mBssrdfScale[i], actual.mBssrdfScale[i],
                                     sTolerance);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(expected.mBssrdfFresnel[i], actual.mBssrdfFresnel[i],
                                     sFresnelTolerance);
    }
    CPPUNIT_ASSERT_EQUAL(expected.mHasVolume, actual.mHasVolume);
    CPPUNIT_ASSERT_DOUBLES_EQUAL(expected.mVolumeScale, actual.mVolumeScale, sTolerance);
}

// Runs the program through the vector builder and, lane by lane, through
// the scalar builder, and checks that every lane matches.
VectorResult
checkAgainstScalar(Fixture& f, const Program& program)
{
    const VectorResult vector = f.runVector(program);
    for (size_t lane = 0; lane < VLEN; ++lane) {
        checkLane(f.runScalar(program, static_cast<int>(lane)), vector.mLanes[lane]);
    }
    f.checkBssrdfConversion(vector);
    return vector;
}

void
checkAlbedos(const VectorResult& result, const std::vector<float>& expected)
{
    for (size_t lane = 0; lane < VLEN; ++lane) {
        const LaneResult& r = result.mLanes[lane];
        CPPUNIT_ASSERT_EQUAL(expected.size(), r.mLobeAlbedo.size());
        for (size_t i = 0; i < expected.size(); ++i) {
            CPPUNIT_ASSERT_DOUBLES_EQUAL(expected[i], r.mLobeAlbedo[i], sFresnelTolerance);
        }
    }
}

} // end anonymous namespace

void
TestBsdfBuilderBranchesv::testMixOfTwo()
{
    Fixture f;
    const VectorResult r = checkAgainstScalar(f, {
        step(START, 0.75f), step(LAMBERT),
        step(NEXT, 0.25f), step(LAMBERT),
        step(END)
    });
    CPPUNIT_ASSERT_EQUAL(2, r.mLobeCount);
    checkAlbedos(r, {0.5f * 0.75f, 0.5f * 0.25f});

    checkAgainstScalar(f, {
        laneStep(START, laneFraction), step(LAMBERT),
        laneStep(NEXT, [](int lane) { return 1.f - laneFraction(lane); }), step(LAMBERT),
        step(END)
    });
}

void
TestBsdfBuilderBranchesv::testNestedMix()
{
    Fixture f;
    const VectorResult r = checkAgainstScalar(f, {
        step(START, 0.5f),
            step(START, 0.4f), step(LAMBERT),
            step(NEXT, 0.6f), step(LAMBERT),
            step(END),
        step(NEXT, 0.5f), step(LAMBERT),
        step(END)
    });
    CPPUNIT_ASSERT_EQUAL(3, r.mLobeCount);
    checkAlbedos(r, {0.5f * 0.2f, 0.5f * 0.3f, 0.5f * 0.5f});

    checkAgainstScalar(f, {
        laneStep(START, laneFraction),
            laneStep(START, [](int lane) { return 1.f - laneFraction(lane); }),
            step(DIELECTRIC_MIRROR),
            step(NEXT, 0.6f), step(LAMBERT),
            step(END),
            step(LAMBERT),
        step(NEXT, 0.5f), step(LAMBERT),
        step(END),
        step(LAMBERT)
    });
}

void
TestBsdfBuilderBranchesv::testLayerOverMix()
{
    Fixture f;
    const VectorResult lambert = checkAgainstScalar(f, {
        step(LAMBERT, 0.5f),
        step(START, 0.75f), step(LAMBERT),
        step(NEXT, 0.25f), step(LAMBERT),
        step(END)
    });
    checkAlbedos(lambert, {0.5f * 0.5f, 0.5f * 0.375f, 0.5f * 0.125f});

    const VectorResult mirror = checkAgainstScalar(f, {
        step(DIELECTRIC_MIRROR),
        step(START, 0.75f), step(LAMBERT),
        step(NEXT, 0.25f), step(LAMBERT),
        step(END)
    });
    CPPUNIT_ASSERT_EQUAL(3, mirror.mLobeCount);
    for (size_t lane = 0; lane < VLEN; ++lane) {
        CPPUNIT_ASSERT_DOUBLES_EQUAL(0.5f * 0.75f * (1.f - sF0),
                                     mirror.mLanes[lane].mLobeAlbedo[1], sFresnelTolerance);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(0.5f * 0.25f * (1.f - sF0),
                                     mirror.mLanes[lane].mLobeAlbedo[2], sFresnelTolerance);
    }

    checkAgainstScalar(f, {
        laneStep(DIELECTRIC_MIRROR, laneFraction),
        laneStep(START, [](int lane) { return 1.f - laneFraction(lane); }), step(LAMBERT),
        step(NEXT, 0.25f), step(LAMBERT),
        step(END)
    });
}

void
TestBsdfBuilderBranchesv::testMixOverBase()
{
    Fixture f;
    const VectorResult empty = checkAgainstScalar(f, {
        step(START, 0.25f), step(LAMBERT),
        step(NEXT, 0.75f),
        step(END),
        step(LAMBERT)
    });
    checkAlbedos(empty, {0.5f * 0.25f, 0.5f * 0.75f});

    const VectorResult mirror = checkAgainstScalar(f, {
        step(START, 0.25f), step(DIELECTRIC_MIRROR),
        step(NEXT, 0.75f), step(LAMBERT),
        step(END),
        step(LAMBERT)
    });
    CPPUNIT_ASSERT_EQUAL(3, mirror.mLobeCount);
    for (size_t lane = 0; lane < VLEN; ++lane) {
        // The base lambert sees 0.25 of the mirror's transmission plus
        // nothing through the 0.75 lambert branch.
        CPPUNIT_ASSERT_DOUBLES_EQUAL(0.5f * 0.25f * (1.f - sF0),
                                     mirror.mLanes[lane].mLobeAlbedo[2], sFresnelTolerance);
    }

    // Lane 0 has no mirror branch, so the group's attenuator must not
    // reach it, while the other lanes need it.
    checkAgainstScalar(f, {
        laneStep(START, laneFraction), step(DIELECTRIC_MIRROR),
        laneStep(NEXT, [](int lane) { return 1.f - laneFraction(lane); }),
        step(END),
        step(LAMBERT)
    });
}

void
TestBsdfBuilderBranchesv::testNoBranches()
{
    Fixture f;
    const Program plainProgram = {
        step(LAMBERT, 0.5f), step(DIELECTRIC_MIRROR), step(LAMBERT)
    };
    const VectorResult plain = checkAgainstScalar(f, plainProgram);
    CPPUNIT_ASSERT_EQUAL(3, plain.mLobeCount);

    Program branchedProgram = {step(START, 1.f)};
    branchedProgram.insert(branchedProgram.end(), plainProgram.begin(), plainProgram.end());
    branchedProgram.push_back(step(END));
    const VectorResult branched = checkAgainstScalar(f, branchedProgram);

    CPPUNIT_ASSERT_EQUAL(plain.mLobeCount, branched.mLobeCount);
    for (size_t lane = 0; lane < VLEN; ++lane) {
        const LaneResult& a = plain.mLanes[lane];
        const LaneResult& b = branched.mLanes[lane];
        CPPUNIT_ASSERT_EQUAL(a.mLobeAlbedo.size(), b.mLobeAlbedo.size());
        for (size_t i = 0; i < a.mLobeAlbedo.size(); ++i) {
            CPPUNIT_ASSERT_EQUAL(a.mLobeAlbedo[i], b.mLobeAlbedo[i]);
        }
    }
}

void
TestBsdfBuilderBranchesv::testZeroWeightBranch()
{
    Fixture f;
    const VectorResult r = checkAgainstScalar(f, {
        step(START, 0.f), step(LAMBERT), step(EMISSION, 1.f),
        step(NEXT, 1.f), step(LAMBERT),
        step(END)
    });
    CPPUNIT_ASSERT_EQUAL(1, r.mLobeCount);
    for (size_t lane = 0; lane < VLEN; ++lane) {
        CPPUNIT_ASSERT_EQUAL(0, r.mLanes[lane].mBranchOpen[0]);
        CPPUNIT_ASSERT_EQUAL(1, r.mLanes[lane].mBranchOpen[1]);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(0.f, r.mLanes[lane].mEmission, sTolerance);
    }
    checkAlbedos(r, {0.5f});

    // Odd lanes hide the first branch, so the nested group under it must
    // stay hidden on those lanes only.
    checkAgainstScalar(f, {
        laneStep(START, [](int lane) { return (lane & 1) ? 0.f : 0.5f; }),
            step(START, 0.5f), step(LAMBERT), step(EMISSION, 1.f),
            step(NEXT, 0.5f), step(DIELECTRIC_MIRROR),
            step(END),
        step(NEXT, 0.5f), step(LAMBERT), step(EMISSION, 2.f),
        step(END),
        step(LAMBERT)
    });
}

void
TestBsdfBuilderBranchesv::testLobeLimit()
{
    Fixture f;
    Program program;
    for (int i = 0; i < sMaxLobes - 1; ++i) {
        program.push_back(step(LAMBERT, 0.01f, sAdditive));
    }
    program.push_back(step(MIRROR_BSDF, 1.f, sAdditive));
    const int logsBefore = f.logCount();
    const VectorResult full = f.runVector(program);
    CPPUNIT_ASSERT_EQUAL(sMaxLobes, full.mLobeCount);
    CPPUNIT_ASSERT(f.logCount() > logsBefore);

    program.push_back(step(MIRROR_BSDF, 1.f, sAdditive));
    program.push_back(step(LAMBERT, 0.01f, sAdditive));
    const VectorResult over = checkAgainstScalar(f, program);
    CPPUNIT_ASSERT_EQUAL(sMaxLobes, over.mLobeCount);

    Program branched = {step(START, 0.5f)};
    branched.insert(branched.end(), program.begin(), program.end());
    branched.push_back(step(NEXT, 0.5f));
    branched.push_back(step(LAMBERT));
    branched.push_back(step(END));
    const VectorResult inBranch = checkAgainstScalar(f, branched);
    CPPUNIT_ASSERT_EQUAL(sMaxLobes, inBranch.mLobeCount);
}

void
TestBsdfBuilderBranchesv::testRandomWalkInTwoBranches()
{
    Fixture f;
    const VectorResult r = checkAgainstScalar(f, {
        step(START, 0.5f), step(RANDOM_WALK),
        step(NEXT, 0.5f), step(RANDOM_WALK),
        step(END)
    });
    CPPUNIT_ASSERT_EQUAL(1, r.mLobeCount);
    CPPUNIT_ASSERT_EQUAL(0, r.mBssrdfCount);
    for (size_t lane = 0; lane < VLEN; ++lane) {
        CPPUNIT_ASSERT(r.mLanes[lane].mHasVolume);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(0.5f, r.mLanes[lane].mVolumeScale, sTolerance);
    }
    checkAlbedos(r, {0.5f * 0.5f});

    checkAgainstScalar(f, {
        laneStep(START, laneFraction), step(NORMALIZED_DIFFUSION),
        laneStep(NEXT, [](int lane) { return 1.f - laneFraction(lane); }), step(RANDOM_WALK),
        step(END)
    });
}

void
TestBsdfBuilderBranchesv::testBssrdfLimit()
{
    Fixture f;
    Program program;
    for (int i = 0; i < sMaxLobes + 2; ++i) {
        program.push_back(step(NORMALIZED_DIFFUSION, 0.01f, sAdditive));
    }
    const int logsBefore = f.logCount();
    const VectorResult r = f.runVector(program);
    CPPUNIT_ASSERT_EQUAL(sMaxLobes, r.mBssrdfCount);
    CPPUNIT_ASSERT(f.logCount() > logsBefore);
    checkAgainstScalar(f, program);
}

void
TestBsdfBuilderBranchesv::testBssrdfUnderBranches()
{
    Fixture f;
    const VectorResult r = checkAgainstScalar(f, {
        step(START, 0.25f), step(DIELECTRIC_MIRROR),
        step(NEXT, 0.75f),
        step(END),
        step(NORMALIZED_DIFFUSION)
    });
    CPPUNIT_ASSERT_EQUAL(1, r.mBssrdfCount);
    for (size_t lane = 0; lane < VLEN; ++lane) {
        CPPUNIT_ASSERT_DOUBLES_EQUAL(1.f - 0.25f * sF0,
                                     r.mLanes[lane].mBssrdfFresnel[0], sFresnelTolerance);
    }

    checkAgainstScalar(f, {
        step(DIELECTRIC_MIRROR, 0.5f),
        laneStep(START, laneFraction), step(DIELECTRIC_MIRROR),
            laneStep(START, [](int lane) { return 1.f - laneFraction(lane); }),
            step(DIELECTRIC_MIRROR),
            step(END),
        step(NEXT, 0.5f), step(LAMBERT, 0.5f),
        step(END),
        step(NORMALIZED_DIFFUSION)
    });
}
