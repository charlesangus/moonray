// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file TestBsdfBuilderBranches.cc

#include "TestBsdfBuilderBranches.h"

#include <moonray/rendering/mcrt_common/ThreadLocalState.h>
#include <moonray/rendering/shading/BsdfBuilder.h>
#include <moonray/rendering/shading/BsdfComponent.h>
#include <moonray/rendering/shading/Intersection.h>
#include <moonray/rendering/shading/ShadingTLState.h>
#include <moonray/rendering/shading/State.h>
#include <moonray/rendering/shading/bsdf/Bsdf.h>
#include <moonray/rendering/shading/bsdf/Fresnel.h>
#include <moonray/rendering/shading/bssrdf/VolumeSubsurface.h>

#include <scene_rdl2/common/math/Color.h>
#include <scene_rdl2/render/util/Memory.h>
#include <scene_rdl2/scene/rdl2/rdl2.h>

using namespace moonray;
using namespace moonray::shading;
using moonray::shading::unittest::TestBsdfBuilderBranches;
using scene_rdl2::math::Color;
using scene_rdl2::math::Vec3f;

namespace {

const float sTolerance = 1e-5f;
const Vec3f sN(0.f, 0.f, 1.f);

// Normal-incidence reflectance of a 1.0 / 1.5 interface.
const float sF0 = 0.04f;

class Harness
{
public:
    Harness() :
        mTls(MNRY_VERIFY(mcrt_common::getFrameUpdateTLS()->mShadingTls.get())),
        mArena(mTls->mArena),
        mMark(mArena->getPtr())
    {
        mCtx.setDsoPath(mCtx.getDsoPath() + ":" + RDL2DSO_PATH + ":dso/material");
        mMaterial = mCtx.createSceneObject("UsdPreviewSurface", "/branches")
                        ->asA<scene_rdl2::rdl2::Material>();
        mMaterial->applyUpdates();

        mIntersection = mArena->allocWithCtor<Intersection>(CACHE_LINE_SIZE);
        mIntersection->setN(sN);
        mIntersection->setNg(sN);
        mIntersection->setWo(sN);
        mIntersection->setMediumIor(1.f);
        mIntersection->setIsEntering(true);
        mIntersection->setIsSubsurfaceAllowed(true);
        mState = mArena->allocWithArgs<State>(mIntersection);
        mBsdf = mArena->allocWithCtor<Bsdf>();
        mBuilder = mArena->allocWithArgs<BsdfBuilder>(*mBsdf, mTls, *mState, mMaterial);
    }

    ~Harness()
    {
        mArena->setPtr(mMark);
    }

    BsdfBuilder& builder() { return *mBuilder; }
    const Bsdf& bsdf() const { return *mBsdf; }
    const scene_rdl2::rdl2::Material* material() const { return mMaterial; }

    void addLambert(float weight, ispc::BsdfBuilderBehavior behavior = ispc::BSDFBUILDER_PHYSICAL)
    {
        mBuilder->addLambertianBRDF(LambertianBRDF(sN, Color(0.5f)), weight, behavior, 0);
    }

    void addDielectricMirror()
    {
        mBuilder->addMirrorBRDF(MirrorBRDF(sN, 1.5f), 1.f, ispc::BSDFBUILDER_PHYSICAL, 0);
    }

    float scale(int lobe) const
    {
        return mBsdf->getLobe(lobe)->getScale().r;
    }

    float fresnelAtNormal(int lobe) const
    {
        const Fresnel* fresnel = mBsdf->getLobe(lobe)->getFresnel();
        return fresnel ? fresnel->eval(1.f).r : 1.f;
    }

private:
    shading::TLState* mTls;
    scene_rdl2::alloc::Arena* mArena;
    uint8_t* mMark;
    scene_rdl2::rdl2::SceneContext mCtx;
    scene_rdl2::rdl2::Material* mMaterial;
    Intersection* mIntersection;
    State* mState;
    Bsdf* mBsdf;
    BsdfBuilder* mBuilder;
};

} // end anonymous namespace

void
TestBsdfBuilderBranches::testMixOfTwo()
{
    Harness h;
    CPPUNIT_ASSERT(h.builder().startBranch(Color(0.75f)));
    h.addLambert(1.f);
    CPPUNIT_ASSERT(h.builder().nextBranch(Color(0.25f)));
    h.addLambert(1.f);
    h.builder().endBranches();

    CPPUNIT_ASSERT_EQUAL(2, h.bsdf().getLobeCount());
    CPPUNIT_ASSERT_DOUBLES_EQUAL(0.75f, h.scale(0), sTolerance);
    CPPUNIT_ASSERT_DOUBLES_EQUAL(0.25f, h.scale(1), sTolerance);
}

void
TestBsdfBuilderBranches::testNestedMix()
{
    Harness h;
    h.builder().startBranch(Color(0.5f));
        h.builder().startBranch(Color(0.4f));
        h.addLambert(1.f);
        h.builder().nextBranch(Color(0.6f));
        h.addLambert(1.f);
        h.builder().endBranches();
    h.builder().nextBranch(Color(0.5f));
    h.addLambert(1.f);
    h.builder().endBranches();

    CPPUNIT_ASSERT_EQUAL(3, h.bsdf().getLobeCount());
    CPPUNIT_ASSERT_DOUBLES_EQUAL(0.2f, h.scale(0), sTolerance);
    CPPUNIT_ASSERT_DOUBLES_EQUAL(0.3f, h.scale(1), sTolerance);
    CPPUNIT_ASSERT_DOUBLES_EQUAL(0.5f, h.scale(2), sTolerance);
}

void
TestBsdfBuilderBranches::testLayerOverMix()
{
    {
        Harness h;
        h.addLambert(0.5f);
        h.builder().startBranch(Color(0.75f));
        h.addLambert(1.f);
        h.builder().nextBranch(Color(0.25f));
        h.addLambert(1.f);
        h.builder().endBranches();

        CPPUNIT_ASSERT_EQUAL(3, h.bsdf().getLobeCount());
        CPPUNIT_ASSERT_DOUBLES_EQUAL(0.5f, h.scale(0), sTolerance);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(0.375f, h.scale(1), sTolerance);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(0.125f, h.scale(2), sTolerance);
    }
    {
        Harness h;
        h.addDielectricMirror();
        h.builder().startBranch(Color(0.75f));
        h.addLambert(1.f);
        h.builder().nextBranch(Color(0.25f));
        h.addLambert(1.f);
        h.builder().endBranches();

        CPPUNIT_ASSERT_EQUAL(3, h.bsdf().getLobeCount());
        CPPUNIT_ASSERT_DOUBLES_EQUAL(0.75f, h.scale(1), sTolerance);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(0.25f, h.scale(2), sTolerance);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(1.f - sF0, h.fresnelAtNormal(1), 1e-4f);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(1.f - sF0, h.fresnelAtNormal(2), 1e-4f);
    }
}

void
TestBsdfBuilderBranches::testMixOverBase()
{
    {
        Harness h;
        h.builder().startBranch(Color(0.25f));
        h.addLambert(1.f);
        h.builder().nextBranch(Color(0.75f));
        h.builder().endBranches();
        h.addLambert(1.f);

        CPPUNIT_ASSERT_EQUAL(2, h.bsdf().getLobeCount());
        CPPUNIT_ASSERT_DOUBLES_EQUAL(0.25f, h.scale(0), sTolerance);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(0.75f, h.scale(1), sTolerance);
    }
    {
        Harness h;
        h.builder().startBranch(Color(0.25f));
        h.addDielectricMirror();
        h.builder().nextBranch(Color(0.75f));
        h.addLambert(1.f);
        h.builder().endBranches();
        h.addLambert(1.f);

        CPPUNIT_ASSERT_EQUAL(3, h.bsdf().getLobeCount());
        CPPUNIT_ASSERT_DOUBLES_EQUAL(0.25f, h.scale(0), sTolerance);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(0.75f, h.scale(1), sTolerance);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(0.25f * (1.f - sF0), h.fresnelAtNormal(2), 1e-4f);
    }
}

void
TestBsdfBuilderBranches::testNoBranches()
{
    Harness plain;
    plain.addLambert(0.5f);
    plain.addDielectricMirror();
    plain.addLambert(1.f);

    CPPUNIT_ASSERT_EQUAL(3, plain.bsdf().getLobeCount());
    CPPUNIT_ASSERT_DOUBLES_EQUAL(0.5f, plain.scale(0), sTolerance);
    CPPUNIT_ASSERT_DOUBLES_EQUAL(0.5f, plain.scale(1), sTolerance);
    CPPUNIT_ASSERT_DOUBLES_EQUAL(1.f - sF0, plain.fresnelAtNormal(2), 1e-4f);

    Harness branched;
    branched.builder().startBranch(Color(1.f));
    branched.addLambert(0.5f);
    branched.addDielectricMirror();
    branched.addLambert(1.f);
    branched.builder().endBranches();

    CPPUNIT_ASSERT_EQUAL(plain.bsdf().getLobeCount(), branched.bsdf().getLobeCount());
    for (int i = 0; i < plain.bsdf().getLobeCount(); ++i) {
        CPPUNIT_ASSERT_EQUAL(plain.scale(i), branched.scale(i));
        CPPUNIT_ASSERT_EQUAL(plain.fresnelAtNormal(i), branched.fresnelAtNormal(i));
    }
}

void
TestBsdfBuilderBranches::testZeroWeightBranch()
{
    Harness h;
    CPPUNIT_ASSERT(!h.builder().startBranch(Color(0.f)));
    h.addLambert(1.f);
    h.builder().addEmission(Color(1.f));
    CPPUNIT_ASSERT(h.builder().nextBranch(Color(1.f)));
    h.addLambert(1.f);
    h.builder().endBranches();

    CPPUNIT_ASSERT_EQUAL(1, h.bsdf().getLobeCount());
    CPPUNIT_ASSERT_DOUBLES_EQUAL(1.f, h.scale(0), sTolerance);
    CPPUNIT_ASSERT_DOUBLES_EQUAL(0.f, h.bsdf().getSelfEmission().r, sTolerance);
}

void
TestBsdfBuilderBranches::testLobeLimit()
{
    Harness h;
    const int limit = static_cast<int>(Bsdf::maxLobes);
    for (int i = 0; i < limit - 1; ++i) {
        h.addLambert(0.01f, ispc::BSDFBUILDER_ADDITIVE);
    }
    const MirrorBSDF glass(sN, 1.5f, Color(1.f), 0.f, 1.5f, 1.f, 1.f);
    h.builder().addMirrorBSDF(glass, 1.f, ispc::BSDFBUILDER_ADDITIVE, 0, 0);
    CPPUNIT_ASSERT_EQUAL(limit, h.bsdf().getLobeCount());

    h.builder().addMirrorBSDF(glass, 1.f, ispc::BSDFBUILDER_ADDITIVE, 0, 0);
    h.addLambert(0.01f, ispc::BSDFBUILDER_ADDITIVE);
    CPPUNIT_ASSERT_EQUAL(limit, h.bsdf().getLobeCount());

    const auto& registry = scene_rdl2::rdl2::Shader::getLogEventRegistry();
    CPPUNIT_ASSERT(registry.getCount(h.material(),
                                     h.material()->getExceededMaxLobesLogEvent()) > 0);
}


void
TestBsdfBuilderBranches::testRandomWalkInTwoBranches()
{
    Harness h;
    const Vec3f n = sN;
    const Color albedo(0.5f);
    const Color radius(1.f);
    const RandomWalkSubsurface walk(n, albedo, radius, 0.f, false,
                                    h.material(), nullptr, nullptr);

    CPPUNIT_ASSERT(h.builder().startBranch(Color(0.5f)));
    h.builder().addRandomWalkSubsurface(walk, 1.f, ispc::BSDFBUILDER_PHYSICAL, 0);
    CPPUNIT_ASSERT(h.builder().nextBranch(Color(0.5f)));
    h.builder().addRandomWalkSubsurface(walk, 1.f, ispc::BSDFBUILDER_PHYSICAL, 0);
    h.builder().endBranches();

    CPPUNIT_ASSERT(h.bsdf().getVolumeSubsurface() != nullptr);
    CPPUNIT_ASSERT_EQUAL(0, h.bsdf().getBssrdfCount());
    CPPUNIT_ASSERT_EQUAL(1, h.bsdf().getLobeCount());
    CPPUNIT_ASSERT_DOUBLES_EQUAL(0.5f, h.scale(0), sTolerance);
    CPPUNIT_ASSERT_DOUBLES_EQUAL(0.5f, h.bsdf().getVolumeSubsurface()->getScale().r,
                                 sTolerance);
}

void
TestBsdfBuilderBranches::testBssrdfLimit()
{
    Harness h;
    const Vec3f n = sN;
    const Color albedo(0.5f);
    const Color radius(1.f);
    const NormalizedDiffusion diffusion(n, albedo, radius, h.material(), nullptr, nullptr);
    const int limit = static_cast<int>(Bsdf::maxLobes);

    for (int i = 0; i < limit + 2; ++i) {
        h.builder().addNormalizedDiffusion(diffusion, 0.01f, ispc::BSDFBUILDER_ADDITIVE, 0);
    }
    CPPUNIT_ASSERT_EQUAL(limit, h.bsdf().getBssrdfCount());

    const auto& registry = scene_rdl2::rdl2::Shader::getLogEventRegistry();
    CPPUNIT_ASSERT(registry.getCount(h.material(),
                                     h.material()->getExceededMaxLobesLogEvent()) > 0);
}
