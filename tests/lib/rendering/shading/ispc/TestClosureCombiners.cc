// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file TestClosureCombiners.cc

#include "TestClosureCombiners.h"
#include "TestClosureCombinersv_ispc_stubs.h"

#include <moonray/rendering/mcrt_common/ThreadLocalState.h>
#include <moonray/rendering/shading/BsdfBuilder.h>
#include <moonray/rendering/shading/Intersection.h>
#include <moonray/rendering/shading/ShadingTLState.h>
#include <moonray/rendering/shading/State.h>
#include <moonray/rendering/shading/ThreadLocalObjectState.h>
#include <moonray/rendering/shading/bsdf/Bsdf.h>
#include <moonray/rendering/shading/bsdf/BsdfSlice.h>
#include <moonray/rendering/shading/bsdf/Fresnel.h>
#include <moonray/rendering/shading/ispc/Shadingv.h>

#include <scene_rdl2/common/math/Color.h>
#include <scene_rdl2/render/util/Memory.h>
#include <scene_rdl2/scene/rdl2/rdl2.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

using namespace moonray;
using namespace moonray::shading;
using moonray::shading::unittest::TestClosureCombiners;
using scene_rdl2::math::Color;
using scene_rdl2::math::Vec3f;
using scene_rdl2::rdl2::AttributeType;
using scene_rdl2::rdl2::SceneObject;

namespace {

const float sTolerance = 1e-5f;
const float sAlbedoTolerance = 1e-4f;
const Vec3f sN(0.f, 0.f, 1.f);

// Normal-incidence reflectance of a 1.0 / 1.5 interface.
const float sF0 = 0.04f;

// Keep in sync with TestClosureCombinersv.ispc
const int sResultMax = 8;
const int sResultLobeCount = 0;
const int sResultScale = 1;
const int sResultAlbedo = sResultScale + 3 * sResultMax;
const int sResultEmission = sResultAlbedo + sResultMax;
const int sResultSize = sResultEmission + 3;

struct Lobe
{
    Color mScale;
    float mAlbedo;
    float mFresnel;
};

struct ShadeResult
{
    std::vector<Lobe> mLobes;
    Color mEmission;
    float mPresence;
};

void
assertColor(const Color& expected, const Color& actual, float tolerance = sTolerance)
{
    CPPUNIT_ASSERT_DOUBLES_EQUAL(expected.r, actual.r, tolerance);
    CPPUNIT_ASSERT_DOUBLES_EQUAL(expected.g, actual.g, tolerance);
    CPPUNIT_ASSERT_DOUBLES_EQUAL(expected.b, actual.b, tolerance);
}

class Scene
{
public:
    Scene() :
        mTls(MNRY_VERIFY(mcrt_common::getFrameUpdateTLS()->mShadingTls.get())),
        mArena(mTls->mArena),
        mMark(mArena->getPtr())
    {
        mCtx.setDsoPath(mCtx.getDsoPath() + ":" + RDL2DSO_PATH + ":dso/material");

        // Mirrors RenderContext: shading::shade() dereferences every shader's
        // per-thread call-stat state without a null check.
        const int numTLS = mcrt_common::getMaxNumTLS();
        mCtx.addCreateSceneObjectCallback([numTLS](SceneObject* obj) {
            if (obj->isA<scene_rdl2::rdl2::Shader>()) {
                scene_rdl2::rdl2::Shader* shader = obj->asA<scene_rdl2::rdl2::Shader>();
                if (!shader->getThreadLocalObjectState()) {
                    shader->setThreadLocalObjectState(ThreadLocalObjectState::alignedAlloc(numTLS));
                }
            }
        });
        mCtx.addDeleteSceneObjectCallback([numTLS](SceneObject* obj) {
            if (obj->isA<scene_rdl2::rdl2::Shader>()) {
                scene_rdl2::rdl2::Shader* shader = obj->asA<scene_rdl2::rdl2::Shader>();
                ThreadLocalObjectState::deallocate(numTLS, shader->getThreadLocalObjectState());
                shader->setThreadLocalObjectState(nullptr);
            }
        });
    }

    ~Scene()
    {
        mArena->setPtr(mMark);
    }

    SceneObject* create(const std::string& className)
    {
        return mCtx.createSceneObject(className, "/" + className + std::to_string(mCount++));
    }

    SceneObject* lobe(float weight, bool mirror = false)
    {
        SceneObject* object = create("TestLobeMaterial");
        set(object, "weight", weight);
        set(object, "mirror", mirror);
        return object;
    }

    template <typename T>
    static void set(SceneObject* object, const std::string& attribute, const T& value)
    {
        SceneObject::UpdateGuard guard(object);
        object->set(attribute, value);
    }

    static void connect(SceneObject* object, const std::string& attribute, SceneObject* child)
    {
        SceneObject::UpdateGuard guard(object);
        object->set(attribute, child);
    }

    // Shades through the scalar and the vector entry points and checks that
    // every lane agrees with the scalar result before returning it.
    ShadeResult shade(SceneObject* root)
    {
        root->applyUpdates();
        const scene_rdl2::rdl2::Material* material = root->asA<scene_rdl2::rdl2::Material>();
        CPPUNIT_ASSERT(material);

        const ShadeResult scalar = shadeScalar(material);
        shadeVectorAndCompare(material, scalar);
        return scalar;
    }

private:
    Intersection* makeIntersection()
    {
        Intersection* isect = mArena->allocWithCtor<Intersection>(CACHE_LINE_SIZE);
        isect->setN(sN);
        isect->setNg(sN);
        isect->setWo(sN);
        isect->setMediumIor(1.f);
        isect->setIsEntering(true);
        isect->setIsSubsurfaceAllowed(true);
        return isect;
    }

    ShadeResult shadeScalar(const scene_rdl2::rdl2::Material* material)
    {
        Intersection* isect = makeIntersection();
        State* state = mArena->allocWithArgs<State>(isect);
        Bsdf* bsdf = mArena->allocWithCtor<Bsdf>();
        BsdfBuilder* builder = mArena->allocWithArgs<BsdfBuilder>(*bsdf, mTls, *state, material);

        // Called directly, as PathIntegrator does: shading::shade() asserts a
        // shading::Material extension, and with one, lobe labelling asserts a
        // Geometry with its own extension, which this test has no use for.
        material->shade(mTls, *state, *builder);

        ShadeResult result;
        const BsdfSlice slice(sN, sN, true, true, ispc::SHADOW_TERMINATOR_FIX_OFF);
        for (int i = 0; i < bsdf->getLobeCount(); ++i) {
            const BsdfLobe* lobe = bsdf->getLobe(i);
            const Fresnel* fresnel = lobe->getFresnel();
            result.mLobes.push_back({lobe->getScale(),
                                     lobe->albedo(slice).r,
                                     fresnel ? fresnel->eval(1.f).r : 1.f});
        }
        result.mEmission = bsdf->getSelfEmission();
        result.mPresence = material->presence(mTls, *state);
        return result;
    }

    void shadeVectorAndCompare(const scene_rdl2::rdl2::Material* material,
                               const ShadeResult& scalar)
    {
        CPPUNIT_ASSERT_EQUAL(static_cast<int>(VLEN), ispc::combinerTestLaneCount());
        CPPUNIT_ASSERT_EQUAL(sResultSize, ispc::combinerTestResultSize());
        CPPUNIT_ASSERT(static_cast<int>(scalar.mLobes.size()) <= sResultMax);

        // The renderer fills a Statev by transposing 32-bit words of
        // Intersections, see convertAOSIntersectionsToSOA().
        MNRY_STATIC_ASSERT(sizeof(Statev) == sizeof(Intersection) * VLEN);
        MNRY_STATIC_ASSERT(sizeof(Intersection) % sizeof(uint32_t) == 0);
        const Intersection* isect = makeIntersection();
        Statev* statev = mArena->alloc<Statev>(CACHE_LINE_SIZE);
        const uint32_t* src = reinterpret_cast<const uint32_t*>(isect);
        uint32_t* dst = reinterpret_cast<uint32_t*>(statev);
        const size_t words = sizeof(Intersection) / sizeof(uint32_t);
        for (size_t w = 0; w < words; ++w) {
            for (size_t lane = 0; lane < VLEN; ++lane) {
                dst[w * VLEN + lane] = src[w];
            }
        }

        // The ISPC code is built with --opt=force-aligned-memory, so the
        // buffer it writes a lane vector of at a time must be aligned.
        float* results = mArena->allocArray<float>(sResultSize * VLEN, CACHE_LINE_SIZE);
        std::fill(results, results + sResultSize * VLEN, 0.f);
        ispc::runCombinerTest(reinterpret_cast<ispc::ShadingTLState*>(mTls),
                              statev,
                              reinterpret_cast<int64_t>(material),
                              results);

        for (size_t lane = 0; lane < VLEN; ++lane) {
            const float* r = results + lane * sResultSize;
            CPPUNIT_ASSERT_EQUAL(static_cast<int>(scalar.mLobes.size()),
                                 static_cast<int>(r[sResultLobeCount]));
            for (size_t i = 0; i < scalar.mLobes.size(); ++i) {
                const float* s = r + sResultScale + 3 * i;
                assertColor(scalar.mLobes[i].mScale, Color(s[0], s[1], s[2]));
                CPPUNIT_ASSERT_DOUBLES_EQUAL(scalar.mLobes[i].mAlbedo,
                                             r[sResultAlbedo + i], sAlbedoTolerance);
            }
            const float* e = r + sResultEmission;
            assertColor(scalar.mEmission, Color(e[0], e[1], e[2]));
        }
    }

    shading::TLState* mTls;
    scene_rdl2::alloc::Arena* mArena;
    uint8_t* mMark;
    scene_rdl2::rdl2::SceneContext mCtx;
    int mCount = 0;
};

void
assertAttribute(const scene_rdl2::rdl2::SceneClass& sceneClass,
                const std::string& name,
                AttributeType type)
{
    const scene_rdl2::rdl2::Attribute* attribute = sceneClass.getAttribute(name);
    CPPUNIT_ASSERT(attribute);
    CPPUNIT_ASSERT_EQUAL(static_cast<int>(type), static_cast<int>(attribute->getType()));
}

} // end anonymous namespace

void
TestClosureCombiners::testAttributes()
{
    Scene scene;
    const AttributeType object = AttributeType::TYPE_SCENE_OBJECT;
    const AttributeType real = AttributeType::TYPE_FLOAT;
    const AttributeType rgb = AttributeType::TYPE_RGB;
    const AttributeType boolean = AttributeType::TYPE_BOOL;

    const std::vector<std::pair<std::string, std::vector<std::pair<std::string, AttributeType>>>>
        classes = {
            {"ND_layer_bsdf",         {{"top", object}, {"base", object}}},
            {"ND_mix_bsdf",           {{"fg", object}, {"bg", object}, {"mix", real}}},
            {"ND_add_bsdf",           {{"in1", object}, {"in2", object}}},
            {"ND_multiply_bsdfF",     {{"in1", object}, {"in2", real}}},
            {"ND_multiply_bsdfC",     {{"in1", object}, {"in2", rgb}}},
            {"ND_surface",            {{"bsdf", object}, {"edf", rgb}, {"opacity", real},
                                       {"thin_walled", boolean}}},
            {"ND_mix_surfaceshader",  {{"fg", object}, {"bg", object}, {"mix", real}}},
        };

    for (const auto& entry : classes) {
        SceneObject* object = scene.create(entry.first);
        CPPUNIT_ASSERT(object->asA<scene_rdl2::rdl2::Material>());
        for (const auto& attribute : entry.second) {
            assertAttribute(object->getSceneClass(), attribute.first, attribute.second);
        }
    }

    SceneObject* mul = scene.create("ND_multiply_bsdfF");
    CPPUNIT_ASSERT_DOUBLES_EQUAL(1.f,
        mul->getSceneClass().getAttribute("in2")->getDefaultValue<float>(), sTolerance);
    SceneObject* surface = scene.create("ND_surface");
    CPPUNIT_ASSERT_DOUBLES_EQUAL(1.f,
        surface->getSceneClass().getAttribute("opacity")->getDefaultValue<float>(), sTolerance);
    CPPUNIT_ASSERT(!surface->getSceneClass().getAttribute("thin_walled")->getDefaultValue<bool>());
}

void
TestClosureCombiners::testMix()
{
    Scene scene;
    SceneObject* mix = scene.create("ND_mix_bsdf");
    Scene::connect(mix, "fg", scene.lobe(1.f));
    Scene::connect(mix, "bg", scene.lobe(1.f));
    Scene::set(mix, "mix", 0.25f);

    const ShadeResult r = scene.shade(mix);
    CPPUNIT_ASSERT_EQUAL(2, static_cast<int>(r.mLobes.size()));
    assertColor(Color(0.75f), r.mLobes[0].mScale);
    assertColor(Color(0.25f), r.mLobes[1].mScale);
}

void
TestClosureCombiners::testMixClamped()
{
    Scene scene;
    SceneObject* mix = scene.create("ND_mix_bsdf");
    Scene::connect(mix, "fg", scene.lobe(1.f));
    Scene::connect(mix, "bg", scene.lobe(1.f));
    Scene::set(mix, "mix", 1.5f);

    const ShadeResult r = scene.shade(mix);
    CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(r.mLobes.size()));
    assertColor(Color(1.f), r.mLobes[0].mScale);
}

void
TestClosureCombiners::testMixUnconnected()
{
    {
        Scene scene;
        SceneObject* mix = scene.create("ND_mix_bsdf");
        Scene::set(mix, "mix", 0.5f);
        const ShadeResult r = scene.shade(mix);
        CPPUNIT_ASSERT_EQUAL(0, static_cast<int>(r.mLobes.size()));
    }
    {
        Scene scene;
        SceneObject* mix = scene.create("ND_mix_bsdf");
        Scene::connect(mix, "fg", scene.lobe(1.f));
        Scene::set(mix, "mix", 0.25f);
        const ShadeResult r = scene.shade(mix);
        CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(r.mLobes.size()));
        assertColor(Color(0.25f), r.mLobes[0].mScale);
    }
}

void
TestClosureCombiners::testLayer()
{
    Scene scene;
    SceneObject* layer = scene.create("ND_layer_bsdf");
    Scene::connect(layer, "top", scene.lobe(0.5f));
    Scene::connect(layer, "base", scene.lobe(1.f));

    const ShadeResult r = scene.shade(layer);
    CPPUNIT_ASSERT_EQUAL(2, static_cast<int>(r.mLobes.size()));
    assertColor(Color(0.5f), r.mLobes[0].mScale);
    assertColor(Color(0.5f), r.mLobes[1].mScale);
}

void
TestClosureCombiners::testLayerDielectricTop()
{
    Scene scene;
    SceneObject* layer = scene.create("ND_layer_bsdf");
    Scene::connect(layer, "top", scene.lobe(1.f, true));
    Scene::connect(layer, "base", scene.lobe(1.f));

    const ShadeResult r = scene.shade(layer);
    CPPUNIT_ASSERT_EQUAL(2, static_cast<int>(r.mLobes.size()));
    CPPUNIT_ASSERT_DOUBLES_EQUAL(1.f - sF0, r.mLobes[1].mFresnel, 1e-4f);
}

void
TestClosureCombiners::testLayerUnconnectedTop()
{
    Scene scene;
    SceneObject* layer = scene.create("ND_layer_bsdf");
    Scene::connect(layer, "base", scene.lobe(1.f));

    const ShadeResult r = scene.shade(layer);
    CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(r.mLobes.size()));
    assertColor(Color(1.f), r.mLobes[0].mScale);
}

void
TestClosureCombiners::testAdd()
{
    Scene scene;
    SceneObject* add = scene.create("ND_add_bsdf");
    Scene::connect(add, "in1", scene.lobe(1.f));
    Scene::connect(add, "in2", scene.lobe(1.f));

    const ShadeResult r = scene.shade(add);
    CPPUNIT_ASSERT_EQUAL(2, static_cast<int>(r.mLobes.size()));
    assertColor(Color(1.f), r.mLobes[0].mScale);
    assertColor(Color(1.f), r.mLobes[1].mScale);
}

void
TestClosureCombiners::testMultiplyFloat()
{
    Scene scene;
    SceneObject* mul = scene.create("ND_multiply_bsdfF");
    Scene::connect(mul, "in1", scene.lobe(1.f));
    Scene::set(mul, "in2", 0.4f);

    const ShadeResult r = scene.shade(mul);
    CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(r.mLobes.size()));
    assertColor(Color(0.4f), r.mLobes[0].mScale);
}

void
TestClosureCombiners::testMultiplyFloatClamped()
{
    Scene scene;
    SceneObject* mul = scene.create("ND_multiply_bsdfF");
    Scene::connect(mul, "in1", scene.lobe(1.f));
    Scene::set(mul, "in2", 3.f);

    const ShadeResult r = scene.shade(mul);
    CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(r.mLobes.size()));
    assertColor(Color(1.f), r.mLobes[0].mScale);
}

void
TestClosureCombiners::testMultiplyColor()
{
    Scene scene;
    SceneObject* mul = scene.create("ND_multiply_bsdfC");
    Scene::connect(mul, "in1", scene.lobe(1.f));
    Scene::set(mul, "in2", scene_rdl2::rdl2::Rgb(0.2f, 0.5f, 1.8f));

    const ShadeResult r = scene.shade(mul);
    CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(r.mLobes.size()));
    assertColor(Color(0.2f, 0.5f, 1.f), r.mLobes[0].mScale);
}

void
TestClosureCombiners::testNestedCombiners()
{
    // A 0.5 mix of a scaled lobe and a layer of two lobes, under a surface.
    Scene scene;
    SceneObject* mul = scene.create("ND_multiply_bsdfF");
    Scene::connect(mul, "in1", scene.lobe(1.f));
    Scene::set(mul, "in2", 0.4f);
    SceneObject* layer = scene.create("ND_layer_bsdf");
    Scene::connect(layer, "top", scene.lobe(0.5f));
    Scene::connect(layer, "base", scene.lobe(1.f));
    SceneObject* mix = scene.create("ND_mix_bsdf");
    Scene::connect(mix, "fg", mul);
    Scene::connect(mix, "bg", layer);
    Scene::set(mix, "mix", 0.5f);
    SceneObject* surface = scene.create("ND_surface");
    Scene::connect(surface, "bsdf", mix);

    const ShadeResult r = scene.shade(surface);
    CPPUNIT_ASSERT_EQUAL(3, static_cast<int>(r.mLobes.size()));
    assertColor(Color(0.25f), r.mLobes[0].mScale);
    assertColor(Color(0.25f), r.mLobes[1].mScale);
    assertColor(Color(0.2f), r.mLobes[2].mScale);
}

void
TestClosureCombiners::testSurface()
{
    Scene scene;
    SceneObject* surface = scene.create("ND_surface");
    Scene::connect(surface, "bsdf", scene.lobe(1.f));
    Scene::set(surface, "edf", scene_rdl2::rdl2::Rgb(0.2f, 0.4f, 0.6f));
    Scene::set(surface, "opacity", 0.3f);

    ShadeResult r = scene.shade(surface);
    CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(r.mLobes.size()));
    assertColor(Color(1.f), r.mLobes[0].mScale);
    assertColor(Color(0.2f, 0.4f, 0.6f), r.mEmission);
    CPPUNIT_ASSERT_DOUBLES_EQUAL(0.3f, r.mPresence, sTolerance);

    Scene::set(surface, "opacity", 1.7f);
    r = scene.shade(surface);
    CPPUNIT_ASSERT_DOUBLES_EQUAL(1.f, r.mPresence, sTolerance);
}

void
TestClosureCombiners::testSurfaceEmissionOnly()
{
    Scene scene;
    SceneObject* surface = scene.create("ND_surface");
    Scene::set(surface, "edf", scene_rdl2::rdl2::Rgb(1.f, 0.5f, 0.25f));

    const ShadeResult r = scene.shade(surface);
    CPPUNIT_ASSERT_EQUAL(0, static_cast<int>(r.mLobes.size()));
    assertColor(Color(1.f, 0.5f, 0.25f), r.mEmission);
    CPPUNIT_ASSERT_DOUBLES_EQUAL(1.f, r.mPresence, sTolerance);
}

void
TestClosureCombiners::testMixSurfaceshader()
{
    Scene scene;
    SceneObject* fg = scene.create("ND_surface");
    Scene::connect(fg, "bsdf", scene.lobe(1.f));
    Scene::set(fg, "edf", scene_rdl2::rdl2::Rgb(1.f, 1.f, 1.f));
    Scene::set(fg, "opacity", 0.5f);
    SceneObject* bg = scene.create("ND_surface");
    Scene::connect(bg, "bsdf", scene.lobe(1.f));
    SceneObject* mix = scene.create("ND_mix_surfaceshader");
    Scene::connect(mix, "fg", fg);
    Scene::connect(mix, "bg", bg);
    Scene::set(mix, "mix", 0.5f);

    // Presence is 0.5 * 1 + 0.5 * 0.5; given a hit, bg is twice as likely.
    const ShadeResult r = scene.shade(mix);
    CPPUNIT_ASSERT_DOUBLES_EQUAL(0.75f, r.mPresence, sTolerance);
    CPPUNIT_ASSERT_EQUAL(2, static_cast<int>(r.mLobes.size()));
    assertColor(Color(2.f / 3.f), r.mLobes[0].mScale);
    assertColor(Color(1.f / 3.f), r.mLobes[1].mScale);
    assertColor(Color(1.f / 3.f), r.mEmission);
}
