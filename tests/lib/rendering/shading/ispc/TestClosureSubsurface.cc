// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file TestClosureSubsurface.cc

#include "TestClosureSubsurface.h"
#include "TestClosureSubsurfacev_ispc_stubs.h"

#include <moonray/rendering/mcrt_common/ThreadLocalState.h>
#include <moonray/rendering/shading/BsdfBuilder.h>
#include <moonray/rendering/shading/Intersection.h>
#include <moonray/rendering/shading/ShadingTLState.h>
#include <moonray/rendering/shading/State.h>
#include <moonray/rendering/shading/ThreadLocalObjectState.h>
#include <moonray/rendering/shading/bsdf/Bsdf.h>
#include <moonray/rendering/shading/bssrdf/Bssrdf.h>
#include <moonray/rendering/shading/bssrdf/NormalizedDiffusion.h>
#include <moonray/rendering/shading/ispc/Shadingv.h>

#include <scene_rdl2/common/math/Color.h>
#include <scene_rdl2/render/util/Memory.h>
#include <scene_rdl2/scene/rdl2/rdl2.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

using namespace moonray;
using namespace moonray::shading;
using moonray::shading::unittest::TestClosureSubsurface;
using scene_rdl2::math::Color;
using scene_rdl2::math::Vec3f;
using scene_rdl2::rdl2::AttributeType;
using scene_rdl2::rdl2::SceneObject;

namespace {

const float sTolerance = 1e-5f;
const float sIorTolerance = 1e-4f;
const Vec3f sZ(0.f, 0.f, 1.f);

// Keep in sync with TestClosureSubsurfacev.ispc
const int sBssrdfMax = 4;

struct Subsurface
{
    Color mScale;
    Color mColor;
    Color mRadius;
    Vec3f mN;
    const scene_rdl2::rdl2::Material* mMaterial;
    scene_rdl2::rdl2::EvalNormalFunc mEvalNormalFn;
};

struct Hit
{
    int mLobeCount;
    std::vector<Subsurface> mBssrdfs;
};

void
assertColor(const Color& expected, const Color& actual, float tolerance = sTolerance)
{
    CPPUNIT_ASSERT_DOUBLES_EQUAL(expected.r, actual.r, tolerance);
    CPPUNIT_ASSERT_DOUBLES_EQUAL(expected.g, actual.g, tolerance);
    CPPUNIT_ASSERT_DOUBLES_EQUAL(expected.b, actual.b, tolerance);
}

void
assertVec(const Vec3f& expected, const Vec3f& actual, float tolerance = sTolerance)
{
    CPPUNIT_ASSERT_DOUBLES_EQUAL(expected.x, actual.x, tolerance);
    CPPUNIT_ASSERT_DOUBLES_EQUAL(expected.y, actual.y, tolerance);
    CPPUNIT_ASSERT_DOUBLES_EQUAL(expected.z, actual.z, tolerance);
}

void
assertSubsurface(const Subsurface& expected, const Subsurface& actual)
{
    assertColor(expected.mScale, actual.mScale);
    assertColor(expected.mColor, actual.mColor);
    assertColor(expected.mRadius, actual.mRadius);
    assertVec(expected.mN, actual.mN);
    CPPUNIT_ASSERT(expected.mMaterial == actual.mMaterial);
    CPPUNIT_ASSERT(expected.mEvalNormalFn == actual.mEvalNormalFn);
}

Subsurface
readBssrdf(const Bssrdf* bssrdf)
{
    CPPUNIT_ASSERT(bssrdf);
    CPPUNIT_ASSERT(dynamic_cast<const NormalizedDiffusionBssrdf*>(bssrdf));
    float color[3] = {0.f, 0.f, 0.f};
    float radius[3] = {0.f, 0.f, 0.f};
    CPPUNIT_ASSERT(bssrdf->getProperty(Bssrdf::PROPERTY_COLOR, color));
    CPPUNIT_ASSERT(bssrdf->getProperty(Bssrdf::PROPERTY_RADIUS, radius));
    return {bssrdf->getScale(),
            Color(color[0], color[1], color[2]),
            Color(radius[0], radius[1], radius[2]),
            bssrdf->getFrame().getN(),
            bssrdf->getMaterial(),
            bssrdf->getEvalNormalFunc()};
}

// mx_artistic_ior from MaterialX's pbrlib GLSL, in double precision.
void
artisticIor(double reflectivity, double edgeColor, double& ior, double& extinction)
{
    const double r = std::min(std::max(reflectivity, 0.0), 0.99);
    const double rSqrt = std::sqrt(r);
    const double nMin = (1.0 - r) / (1.0 + r);
    const double nMax = (1.0 + rSqrt) / (1.0 - rSqrt);
    ior = nMax * (1.0 - edgeColor) + nMin * edgeColor;
    const double np1 = ior + 1.0;
    const double nm1 = ior - 1.0;
    const double k2 = std::max((np1 * np1 * r - nm1 * nm1) / (1.0 - r), 0.0);
    extinction = std::sqrt(k2);
}

void
assertRelative(double expected, float actual)
{
    CPPUNIT_ASSERT_DOUBLES_EQUAL(expected, actual, sIorTolerance * std::max(1.0, std::abs(expected)));
}

class Scene
{
public:
    Scene() :
        mTls(MNRY_VERIFY(mcrt_common::getFrameUpdateTLS()->mShadingTls.get())),
        mArena(mTls->mArena),
        mMark(mArena->getPtr())
    {
        mCtx.setDsoPath(mCtx.getDsoPath() + ":" + RDL2DSO_PATH + ":dso/material:dso/map");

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
    Hit shade(SceneObject* root)
    {
        root->applyUpdates();
        const scene_rdl2::rdl2::Material* material = root->asA<scene_rdl2::rdl2::Material>();
        CPPUNIT_ASSERT(material);

        const Hit scalar = shadeScalar(material);
        shadeVectorAndCompare(material, scalar);
        return scalar;
    }

    // Samples the map through the scalar and the vector entry points and
    // checks that every lane agrees with the scalar result before returning it.
    Color sample(SceneObject* object)
    {
        object->applyUpdates();
        const scene_rdl2::rdl2::Map* map = object->asA<scene_rdl2::rdl2::Map>();
        CPPUNIT_ASSERT(map);

        Intersection* isect = makeIntersection();
        State* state = mArena->allocWithArgs<State>(isect);
        Color scalar(0.f);
        map->sample(mTls, *state, &scalar);

        Colorv* result = mArena->alloc<Colorv>(CACHE_LINE_SIZE);
        samplev(map, mTls, makeStatev(), result);
        for (size_t lane = 0; lane < VLEN; ++lane) {
            CPPUNIT_ASSERT_DOUBLES_EQUAL(scalar.r, result->r[lane],
                                         sIorTolerance * std::max(1.f, std::abs(scalar.r)));
            CPPUNIT_ASSERT_DOUBLES_EQUAL(scalar.g, result->g[lane],
                                         sIorTolerance * std::max(1.f, std::abs(scalar.g)));
            CPPUNIT_ASSERT_DOUBLES_EQUAL(scalar.b, result->b[lane],
                                         sIorTolerance * std::max(1.f, std::abs(scalar.b)));
        }
        return scalar;
    }

private:
    Intersection* makeIntersection()
    {
        Intersection* isect = mArena->allocWithCtor<Intersection>(CACHE_LINE_SIZE);
        isect->setN(sZ);
        isect->setNg(sZ);
        isect->setWo(sZ);
        isect->setMediumIor(1.f);
        isect->setIsEntering(true);
        isect->setIsSubsurfaceAllowed(true);
        return isect;
    }

    // The renderer fills a Statev by transposing 32-bit words of
    // Intersections, see convertAOSIntersectionsToSOA().
    Statev* makeStatev()
    {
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
        return statev;
    }

    Hit shadeScalar(const scene_rdl2::rdl2::Material* material)
    {
        Intersection* isect = makeIntersection();
        State* state = mArena->allocWithArgs<State>(isect);
        Bsdf* bsdf = mArena->allocWithCtor<Bsdf>();
        BsdfBuilder* builder = mArena->allocWithArgs<BsdfBuilder>(*bsdf, mTls, *state, material);

        // Called directly, as PathIntegrator does: shading::shade() asserts a
        // shading::Material extension, and with one, lobe labelling asserts a
        // Geometry with its own extension, which this test has no use for.
        material->shade(mTls, *state, *builder);

        Hit hit;
        hit.mLobeCount = bsdf->getLobeCount();
        for (int i = 0; i < bsdf->getBssrdfCount(); ++i) {
            hit.mBssrdfs.push_back(readBssrdf(bsdf->getBssrdf(i)));
        }
        return hit;
    }

    void shadeVectorAndCompare(const scene_rdl2::rdl2::Material* material, const Hit& scalar)
    {
        CPPUNIT_ASSERT_EQUAL(static_cast<int>(VLEN), ispc::subsurfaceTestLaneCount());
        CPPUNIT_ASSERT_EQUAL(sBssrdfMax, ispc::subsurfaceTestMax());

        // The ISPC code is built with --opt=force-aligned-memory, so the
        // buffer it writes a lane vector of at a time must be aligned.
        int* laneLobes = mArena->allocArray<int>(VLEN, CACHE_LINE_SIZE);
        std::fill(laneLobes, laneLobes + VLEN, -1);
        int numBssrdfs = 0;
        int64_t bssrdfs[sBssrdfMax] = {0, 0, 0, 0};
        ispc::runSubsurfaceTest(reinterpret_cast<ispc::ShadingTLState*>(mTls),
                                makeStatev(),
                                reinterpret_cast<int64_t>(material),
                                laneLobes,
                                &numBssrdfs,
                                bssrdfs);
        CPPUNIT_ASSERT(numBssrdfs <= sBssrdfMax);

        for (size_t lane = 0; lane < VLEN; ++lane) {
            CPPUNIT_ASSERT_EQUAL(scalar.mLobeCount, laneLobes[lane]);
            std::vector<Subsurface> converted;
            for (int i = 0; i < numBssrdfs; ++i) {
                const Bssrdfv* bssrdfv = reinterpret_cast<const Bssrdfv*>(bssrdfs[i]);
                if (bssrdfv->mMask & (1 << lane)) {
                    converted.push_back(readBssrdf(createBSSRDF(mArena, bssrdfv,
                                                                static_cast<int>(lane))));
                }
            }
            CPPUNIT_ASSERT_EQUAL(scalar.mBssrdfs.size(), converted.size());
            for (size_t i = 0; i < converted.size(); ++i) {
                assertSubsurface(scalar.mBssrdfs[i], converted[i]);
            }
        }
    }

    shading::TLState* mTls;
    scene_rdl2::alloc::Arena* mArena;
    uint8_t* mMark;
    scene_rdl2::rdl2::SceneContext mCtx;
    int mCount = 0;
};

SceneObject*
subsurface(Scene& scene, float weight, const Color& color, const Color& radius)
{
    SceneObject* object = scene.create("ND_subsurface_bsdf");
    Scene::set(object, "weight", weight);
    Scene::set(object, "color", scene_rdl2::rdl2::Rgb(color.r, color.g, color.b));
    Scene::set(object, "radius", scene_rdl2::rdl2::Rgb(radius.r, radius.g, radius.b));
    return object;
}

const scene_rdl2::rdl2::Attribute*
assertAttribute(SceneObject* object, const std::string& name, AttributeType type)
{
    const scene_rdl2::rdl2::Attribute* attribute = object->getSceneClass().getAttribute(name);
    CPPUNIT_ASSERT(attribute);
    CPPUNIT_ASSERT_EQUAL(static_cast<int>(type), static_cast<int>(attribute->getType()));
    return attribute;
}

Color
defaultColor(SceneObject* object, const std::string& name)
{
    return object->getSceneClass().getAttribute(name)->getDefaultValue<scene_rdl2::rdl2::Rgb>();
}

} // end anonymous namespace

void
TestClosureSubsurface::testAttributes()
{
    Scene scene;
    const AttributeType object = AttributeType::TYPE_SCENE_OBJECT;
    const AttributeType real = AttributeType::TYPE_FLOAT;
    const AttributeType rgb = AttributeType::TYPE_RGB;
    const AttributeType integer = AttributeType::TYPE_INT;

    SceneObject* sss = scene.create("ND_subsurface_bsdf");
    CPPUNIT_ASSERT(sss->asA<scene_rdl2::rdl2::Material>());
    for (const std::string& name : {"weight", "color", "radius"}) {
        const AttributeType type = name == "weight" ? real : rgb;
        CPPUNIT_ASSERT(assertAttribute(sss, name, type)->isBindable());
    }
    assertAttribute(sss, "anisotropy", real);
    const scene_rdl2::rdl2::Attribute* normal = assertAttribute(sss, "normal", object);
    CPPUNIT_ASSERT(scene_rdl2::rdl2::INTERFACE_NORMALMAP == normal->getObjectType());
    CPPUNIT_ASSERT(!normal->getDefaultValue<SceneObject*>());
    const scene_rdl2::rdl2::SceneClass& sssClass = sss->getSceneClass();
    CPPUNIT_ASSERT_DOUBLES_EQUAL(1.f, sssClass.getAttribute("weight")->getDefaultValue<float>(),
                                 sTolerance);
    assertColor(Color(0.18f), defaultColor(sss, "color"));
    assertColor(Color(1.f), defaultColor(sss, "radius"));
    CPPUNIT_ASSERT_DOUBLES_EQUAL(0.f, sssClass.getAttribute("anisotropy")->getDefaultValue<float>(),
                                 sTolerance);

    SceneObject* artistic = scene.create("ND_artistic_ior");
    CPPUNIT_ASSERT(artistic->asA<scene_rdl2::rdl2::Map>());
    CPPUNIT_ASSERT(assertAttribute(artistic, "reflectivity", rgb)->isBindable());
    CPPUNIT_ASSERT(assertAttribute(artistic, "edge_color", rgb)->isBindable());
    assertColor(Color(0.944f, 0.776f, 0.373f), defaultColor(artistic, "reflectivity"));
    assertColor(Color(0.998f, 0.981f, 0.751f), defaultColor(artistic, "edge_color"));
    const scene_rdl2::rdl2::Attribute* output = assertAttribute(artistic, "output", integer);
    CPPUNIT_ASSERT(output->isEnumerable());
    CPPUNIT_ASSERT_EQUAL(0, output->getDefaultValue<int>());
    CPPUNIT_ASSERT_EQUAL(std::string("ior"), output->getEnumDescription(0));
    CPPUNIT_ASSERT_EQUAL(std::string("extinction"), output->getEnumDescription(1));
}

void
TestClosureSubsurface::testOneBssrdf()
{
    Scene scene;
    const Color color(0.8f, 0.4f, 0.2f);
    const Color radius(1.f, 0.5f, 0.25f);
    SceneObject* sss = subsurface(scene, 0.6f, color, radius);
    Scene::set(sss, "anisotropy", 0.7f);

    const Hit hit = scene.shade(sss);
    CPPUNIT_ASSERT_EQUAL(0, hit.mLobeCount);
    CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(hit.mBssrdfs.size()));
    const Subsurface& b = hit.mBssrdfs[0];
    assertColor(Color(0.6f), b.mScale);
    assertColor(color, b.mColor);
    // MoonRay reads its radius as the diffuse mean free path.
    assertColor(radius, b.mRadius);
    assertVec(sZ, b.mN);
    // The leaf, not a root, is the BSSRDF's material, and with no normal map
    // the integrator keeps the exit point's own normal.
    CPPUNIT_ASSERT(b.mMaterial == sss->asA<scene_rdl2::rdl2::Material>());
    CPPUNIT_ASSERT(b.mEvalNormalFn == nullptr);
}

void
TestClosureSubsurface::testWeight()
{
    {
        Scene scene;
        const Hit hit = scene.shade(subsurface(scene, 0.f, Color(0.5f), Color(1.f)));
        CPPUNIT_ASSERT_EQUAL(0, hit.mLobeCount);
        CPPUNIT_ASSERT_EQUAL(0, static_cast<int>(hit.mBssrdfs.size()));
    }
    {
        Scene scene;
        const Hit hit = scene.shade(subsurface(scene, 1.5f, Color(0.5f), Color(1.f)));
        CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(hit.mBssrdfs.size()));
        assertColor(Color(1.f), hit.mBssrdfs[0].mScale);
    }
}

void
TestClosureSubsurface::testMixKeepsBothWeights()
{
    Scene scene;
    const Color colorFg(0.9f, 0.6f, 0.3f);
    const Color radiusFg(2.f, 1.f, 0.5f);
    const Color colorBg(0.2f, 0.5f, 0.7f);
    const Color radiusBg(0.1f, 0.3f, 0.6f);
    SceneObject* fg = subsurface(scene, 0.8f, colorFg, radiusFg);
    SceneObject* bg = subsurface(scene, 0.5f, colorBg, radiusBg);
    SceneObject* mix = scene.create("ND_mix_bsdf");
    Scene::connect(mix, "fg", fg);
    Scene::connect(mix, "bg", bg);
    Scene::set(mix, "mix", 0.25f);

    const Hit hit = scene.shade(mix);
    CPPUNIT_ASSERT_EQUAL(0, hit.mLobeCount);
    CPPUNIT_ASSERT_EQUAL(2, static_cast<int>(hit.mBssrdfs.size()));

    const scene_rdl2::rdl2::Material* fgMaterial = fg->asA<scene_rdl2::rdl2::Material>();
    const scene_rdl2::rdl2::Material* bgMaterial = bg->asA<scene_rdl2::rdl2::Material>();
    bool seenFg = false;
    bool seenBg = false;
    for (const Subsurface& b : hit.mBssrdfs) {
        if (b.mMaterial == fgMaterial) {
            seenFg = true;
            assertColor(Color(0.25f * 0.8f), b.mScale);
            assertColor(colorFg, b.mColor);
            assertColor(radiusFg, b.mRadius);
        } else {
            CPPUNIT_ASSERT(b.mMaterial == bgMaterial);
            seenBg = true;
            assertColor(Color(0.75f * 0.5f), b.mScale);
            assertColor(colorBg, b.mColor);
            assertColor(radiusBg, b.mRadius);
        }
    }
    CPPUNIT_ASSERT(seenFg && seenBg);
}

void
TestClosureSubsurface::testArtisticIor()
{
    // The last pair reaches both ends of the reflectivity clamp.
    const std::vector<std::pair<Color, Color>> pairs = {
        {Color(0.944f, 0.776f, 0.373f), Color(0.998f, 0.981f, 0.751f)},
        {Color(0.5f, 0.2f, 0.05f),      Color(0.9f, 0.5f, 0.1f)},
        {Color(0.f, 0.3f, 1.2f),        Color(0.f, 1.f, 0.5f)},
    };

    for (const auto& pair : pairs) {
        Scene scene;
        auto artistic = [&scene, &pair](int output) {
            SceneObject* map = scene.create("ND_artistic_ior");
            Scene::set(map, "reflectivity",
                       scene_rdl2::rdl2::Rgb(pair.first.r, pair.first.g, pair.first.b));
            Scene::set(map, "edge_color",
                       scene_rdl2::rdl2::Rgb(pair.second.r, pair.second.g, pair.second.b));
            Scene::set(map, "output", output);
            return scene.sample(map);
        };
        const Color ior = artistic(0);
        const Color extinction = artistic(1);

        for (int c = 0; c < 3; ++c) {
            double expectedIor = 0.0;
            double expectedExtinction = 0.0;
            artisticIor(pair.first[c], pair.second[c], expectedIor, expectedExtinction);
            assertRelative(expectedIor, ior[c]);
            assertRelative(expectedExtinction, extinction[c]);
        }
    }
}
