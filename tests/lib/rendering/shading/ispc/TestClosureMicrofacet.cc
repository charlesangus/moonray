// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file TestClosureMicrofacet.cc

#include "TestClosureMicrofacet.h"
#include "TestClosureMicrofacetv_ispc_stubs.h"

#include <moonray/rendering/mcrt_common/ThreadLocalState.h>
#include <moonray/rendering/shading/BsdfBuilder.h>
#include <moonray/rendering/shading/BsdfComponent.h>
#include <moonray/rendering/shading/Intersection.h>
#include <moonray/rendering/shading/ShadingTLState.h>
#include <moonray/rendering/shading/State.h>
#include <moonray/rendering/shading/ThreadLocalObjectState.h>
#include <moonray/rendering/shading/bsdf/Bsdf.h>
#include <moonray/rendering/shading/bsdf/BsdfSlice.h>
#include <moonray/rendering/shading/bsdf/Fresnel.h>
#include <moonray/rendering/shading/bsdf/cook_torrance/BsdfCookTorrance.h>
#include <moonray/rendering/shading/ispc/Shadingv.h>

#include <scene_rdl2/common/math/Color.h>
#include <scene_rdl2/common/math/Constants.h>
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
using moonray::shading::unittest::TestClosureMicrofacet;
using scene_rdl2::math::Color;
using scene_rdl2::math::Vec2f;
using scene_rdl2::math::Vec3f;
using scene_rdl2::rdl2::AttributeType;
using scene_rdl2::rdl2::SceneObject;

namespace {

const float sTolerance = 1e-5f;
const float sAlbedoTolerance = 1e-4f;
const Vec3f sZ(0.f, 0.f, 1.f);
// 10 degrees off the view direction. At the peak of a sharp lobe a one-ulp
// error in the scalar half vector, from rsqrt's approximation, moves the GGX
// value by 0.24% at alpha 0.01; off the peak the same error is negligible.
// Keep in sync with TestClosureMicrofacetv.ispc
const Vec3f sWi(0.17364818f, 0.f, 0.98480775f);
// sWi mirrored below the surface, for transmission lobes.
const Vec3f sWiT(0.17364818f, 0.f, -0.98480775f);

// Keep in sync with TestClosureMicrofacetv.ispc
const int sResultMax = 4;
const int sResultLobeCount = 0;
const int sResultLobes = 1;
const int sLobeType = 0;
const int sLobeScale = 1;
const int sLobeAlbedo = 4;
const int sLobeFresnel = 7;
const int sLobeNormal = 8;
const int sLobeEval = 11;
const int sLobeRoughness = 12;
const int sLobeEvalT = 14;
const int sLobeSize = 15;
const int sResultSize = sResultLobes + sResultMax * sLobeSize;

const int sDiffuseReflection = BsdfLobe::REFLECTION | BsdfLobe::DIFFUSE;
const int sDiffuseTransmission = BsdfLobe::TRANSMISSION | BsdfLobe::DIFFUSE;
const int sGlossyReflection = BsdfLobe::REFLECTION | BsdfLobe::GLOSSY;
const int sGlossyTransmission = BsdfLobe::TRANSMISSION | BsdfLobe::GLOSSY;

struct Lobe
{
    int mType;
    Color mScale;
    Color mAlbedo;
    float mFresnel;
    Vec3f mNormal;
    float mEval;
    Vec2f mRoughness;
    float mEvalT;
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

// Microfacet values reach the hundreds near a sharp peak, so they are
// compared relative to their size.
void
assertRelative(float expected, float actual, float tolerance)
{
    CPPUNIT_ASSERT_DOUBLES_EQUAL(expected, actual,
                                 tolerance * std::max(1.f, std::abs(expected)));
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

    // The geometric normal and the view direction stay on +Z.
    void setShadingNormal(const Vec3f& N)
    {
        mN = N;
    }

    // Shades through the scalar and the vector entry points and checks that
    // every lane agrees with the scalar result before returning it.
    std::vector<Lobe> shade(SceneObject* root)
    {
        root->applyUpdates();
        const scene_rdl2::rdl2::Material* material = root->asA<scene_rdl2::rdl2::Material>();
        CPPUNIT_ASSERT(material);

        const std::vector<Lobe> scalar = shadeScalar(material);
        shadeVectorAndCompare(material, scalar);
        return scalar;
    }

private:
    Intersection* makeIntersection()
    {
        Intersection* isect = mArena->allocWithCtor<Intersection>(CACHE_LINE_SIZE);
        isect->setN(mN);
        isect->setNg(sZ);
        isect->setWo(sZ);
        isect->setMediumIor(1.f);
        isect->setIsEntering(true);
        isect->setIsSubsurfaceAllowed(true);
        return isect;
    }

    std::vector<Lobe> shadeScalar(const scene_rdl2::rdl2::Material* material)
    {
        Intersection* isect = makeIntersection();
        State* state = mArena->allocWithArgs<State>(isect);
        Bsdf* bsdf = mArena->allocWithCtor<Bsdf>();
        BsdfBuilder* builder = mArena->allocWithArgs<BsdfBuilder>(*bsdf, mTls, *state, material);

        // Called directly, as PathIntegrator does: shading::shade() asserts a
        // shading::Material extension, and with one, lobe labelling asserts a
        // Geometry with its own extension, which this test has no use for.
        material->shade(mTls, *state, *builder);

        std::vector<Lobe> lobes;
        const BsdfSlice slice(sZ, sZ, true, true, ispc::SHADOW_TERMINATOR_FIX_OFF);
        for (int i = 0; i < bsdf->getLobeCount(); ++i) {
            const BsdfLobe* lobe = bsdf->getLobe(i);
            const Fresnel* fresnel = lobe->getFresnel();
            float normal[3] = {0.f, 0.f, 0.f};
            lobe->getProperty(BsdfLobe::PROPERTY_NORMAL, normal);
            float roughness[2] = {0.f, 0.f};
            if (lobe->hasProperty(BsdfLobe::PROPERTY_ROUGHNESS)) {
                lobe->getProperty(BsdfLobe::PROPERTY_ROUGHNESS, roughness);
            }
            lobes.push_back({static_cast<int>(lobe->getType()),
                             lobe->getScale(),
                             lobe->albedo(slice),
                             fresnel ? fresnel->eval(1.f).r : 1.f,
                             Vec3f(normal[0], normal[1], normal[2]),
                             lobe->eval(slice, sWi).r,
                             Vec2f(roughness[0], roughness[1]),
                             lobe->eval(slice, sWiT).r});
        }
        return lobes;
    }

    void shadeVectorAndCompare(const scene_rdl2::rdl2::Material* material,
                               const std::vector<Lobe>& scalar)
    {
        CPPUNIT_ASSERT_EQUAL(static_cast<int>(VLEN), ispc::microfacetTestLaneCount());
        CPPUNIT_ASSERT_EQUAL(sResultSize, ispc::microfacetTestResultSize());
        CPPUNIT_ASSERT(static_cast<int>(scalar.size()) <= sResultMax);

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
        ispc::runMicrofacetTest(reinterpret_cast<ispc::ShadingTLState*>(mTls),
                          statev,
                          reinterpret_cast<int64_t>(material),
                          results);

        for (size_t lane = 0; lane < VLEN; ++lane) {
            const float* r = results + lane * sResultSize;
            CPPUNIT_ASSERT_EQUAL(static_cast<int>(scalar.size()),
                                 static_cast<int>(r[sResultLobeCount]));
            for (size_t i = 0; i < scalar.size(); ++i) {
                const float* l = r + sResultLobes + i * sLobeSize;
                const Lobe& s = scalar[i];
                CPPUNIT_ASSERT_EQUAL(s.mType, static_cast<int>(l[sLobeType]));
                assertColor(s.mScale, Color(l[sLobeScale], l[sLobeScale + 1], l[sLobeScale + 2]));
                assertRelative(s.mAlbedo.r, l[sLobeAlbedo], sAlbedoTolerance);
                assertRelative(s.mAlbedo.g, l[sLobeAlbedo + 1], sAlbedoTolerance);
                assertRelative(s.mAlbedo.b, l[sLobeAlbedo + 2], sAlbedoTolerance);
                CPPUNIT_ASSERT_DOUBLES_EQUAL(s.mFresnel, l[sLobeFresnel], sAlbedoTolerance);
                assertVec(s.mNormal,
                          Vec3f(l[sLobeNormal], l[sLobeNormal + 1], l[sLobeNormal + 2]));
                assertRelative(s.mEval, l[sLobeEval], sAlbedoTolerance);
                CPPUNIT_ASSERT_DOUBLES_EQUAL(s.mRoughness.x, l[sLobeRoughness], sTolerance);
                CPPUNIT_ASSERT_DOUBLES_EQUAL(s.mRoughness.y, l[sLobeRoughness + 1], sTolerance);
                assertRelative(s.mEvalT, l[sLobeEvalT], sAlbedoTolerance);
            }
        }
    }

    shading::TLState* mTls;
    scene_rdl2::alloc::Arena* mArena;
    uint8_t* mMark;
    scene_rdl2::rdl2::SceneContext mCtx;
    Vec3f mN = sZ;
    int mCount = 0;
};

const std::string sDielectric = "ND_dielectric_bsdf";
const std::string sConductor = "ND_conductor_bsdf";
const std::string sSchlick = "ND_generalized_schlick_bsdf";

SceneObject*
microfacet(Scene& scene, const std::string& className, float weight, const Vec2f& alpha,
           const std::string& scatterMode = "R")
{
    SceneObject* object = scene.create(className);
    Scene::set(object, "weight", weight);
    Scene::set(object, "roughness", scene_rdl2::rdl2::Vec2f(alpha.x, alpha.y));
    if (className != sConductor) {
        Scene::set(object, "scatter_mode", std::string(scatterMode));
    }
    return object;
}

void
setColor(SceneObject* object, const std::string& attribute, const Color& color)
{
    Scene::set(object, attribute, scene_rdl2::rdl2::Rgb(color.r, color.g, color.b));
}

SceneObject*
overBase(Scene& scene, SceneObject* top)
{
    SceneObject* base = scene.create("TestLobeMaterial");
    SceneObject* layer = scene.create("ND_layer_bsdf");
    Scene::connect(layer, "top", top);
    Scene::connect(layer, "base", base);
    return layer;
}

void
assertAttribute(const scene_rdl2::rdl2::SceneClass& sceneClass,
                const std::string& name,
                AttributeType type)
{
    const scene_rdl2::rdl2::Attribute* attribute = sceneClass.getAttribute(name);
    CPPUNIT_ASSERT(attribute);
    CPPUNIT_ASSERT_EQUAL(static_cast<int>(type), static_cast<int>(attribute->getType()));
}

template <typename T>
T
defaultValue(SceneObject* object, const std::string& name)
{
    return object->getSceneClass().getAttribute(name)->getDefaultValue<T>();
}

bool
bindable(SceneObject* object, const std::string& name)
{
    return object->getSceneClass().getAttribute(name)->isBindable();
}

float
dielectricF0(float ior)
{
    const float r = (ior - 1.f) / (ior + 1.f);
    return r * r;
}

float
conductorF0(float n, float k)
{
    return ((n - 1.f) * (n - 1.f) + k * k) / ((n + 1.f) * (n + 1.f) + k * k);
}

void
assertRoughness(const Vec2f& expected, const Lobe& lobe)
{
    CPPUNIT_ASSERT_DOUBLES_EQUAL(expected.x, lobe.mRoughness.x, sTolerance);
    CPPUNIT_ASSERT_DOUBLES_EQUAL(expected.y, lobe.mRoughness.y, sTolerance);
}

// Halving a lobe's scale or its Fresnel weight halves every term of its
// value exactly, so the only error allowed is float rounding.
const float sHalfTolerance = 1e-6f;

void
assertHalf(float full, float half)
{
    CPPUNIT_ASSERT(full > 0.f);
    assertRelative(0.5f * full, half, sHalfTolerance);
}

float
evalLobe(BsdfLobe& lobe, const Vec3f& wi, const Color& scale, Fresnel* fresnel)
{
    lobe.setScale(scale);
    lobe.setFresnel(fresnel);
    const BsdfSlice slice(sZ, sZ, true, true, ispc::SHADOW_TERMINATOR_FIX_OFF);
    return lobe.eval(slice, wi).r;
}

// Checks the lobe's value halves with its scale and with its Fresnel weight,
// and that the energy-compensation term is part of that value.
void
assertReflectionScales(BsdfLobe& lobe, BsdfLobe& uncompensated, Fresnel& fresnel)
{
    fresnel.setWeight(1.f);
    const float full = evalLobe(lobe, sWi, Color(1.f), &fresnel);
    CPPUNIT_ASSERT(full > evalLobe(uncompensated, sWi, Color(1.f), &fresnel) * (1.f + 1e-3f));
    assertHalf(full, evalLobe(lobe, sWi, Color(0.5f), &fresnel));

    fresnel.setWeight(0.5f);
    assertHalf(full, evalLobe(lobe, sWi, Color(1.f), &fresnel));
}

} // end anonymous namespace

void
TestClosureMicrofacet::testAttributes()
{
    Scene scene;
    const AttributeType object = AttributeType::TYPE_SCENE_OBJECT;
    const AttributeType real = AttributeType::TYPE_FLOAT;
    const AttributeType rgb = AttributeType::TYPE_RGB;
    const AttributeType vec2 = AttributeType::TYPE_VEC2F;
    const AttributeType vec3 = AttributeType::TYPE_VEC3F;
    const AttributeType boolean = AttributeType::TYPE_BOOL;
    const AttributeType string = AttributeType::TYPE_STRING;

    const std::vector<std::pair<std::string, AttributeType>> common = {
        {"weight", real}, {"roughness", vec2}, {"retroreflective", boolean},
        {"thinfilm_thickness", real}, {"thinfilm_ior", real}, {"normal", object},
        {"tangent", vec3}, {"distribution", string}};
    const std::vector<std::pair<std::string, std::vector<std::pair<std::string, AttributeType>>>>
        classes = {
            {sDielectric, {{"tint", rgb}, {"ior", real}, {"scatter_mode", string}}},
            {sConductor,  {{"ior", rgb}, {"extinction", rgb}}},
            {sSchlick,    {{"color0", rgb}, {"color82", rgb}, {"color90", rgb},
                           {"exponent", real}, {"scatter_mode", string}}},
        };

    for (const auto& entry : classes) {
        SceneObject* obj = scene.create(entry.first);
        CPPUNIT_ASSERT(obj->asA<scene_rdl2::rdl2::Material>());
        const scene_rdl2::rdl2::SceneClass& sceneClass = obj->getSceneClass();
        for (const auto& attribute : common) {
            assertAttribute(sceneClass, attribute.first, attribute.second);
        }
        for (const auto& attribute : entry.second) {
            assertAttribute(sceneClass, attribute.first, attribute.second);
        }
        CPPUNIT_ASSERT(bindable(obj, "weight"));
        CPPUNIT_ASSERT(bindable(obj, "roughness"));
        CPPUNIT_ASSERT(bindable(obj, "tangent"));
        CPPUNIT_ASSERT(scene_rdl2::rdl2::INTERFACE_NORMALMAP ==
                       sceneClass.getAttribute("normal")->getObjectType());
        CPPUNIT_ASSERT(!defaultValue<SceneObject*>(obj, "normal"));
        CPPUNIT_ASSERT_DOUBLES_EQUAL(1.f, defaultValue<float>(obj, "weight"), sTolerance);
        const Vec2f roughness = defaultValue<scene_rdl2::rdl2::Vec2f>(obj, "roughness");
        CPPUNIT_ASSERT_DOUBLES_EQUAL(0.05f, roughness.x, sTolerance);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(0.05f, roughness.y, sTolerance);
        assertVec(Vec3f(0.f), defaultValue<scene_rdl2::rdl2::Vec3f>(obj, "tangent"));
        CPPUNIT_ASSERT(!defaultValue<bool>(obj, "retroreflective"));
        CPPUNIT_ASSERT_DOUBLES_EQUAL(0.f, defaultValue<float>(obj, "thinfilm_thickness"), sTolerance);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(1.5f, defaultValue<float>(obj, "thinfilm_ior"), sTolerance);
        CPPUNIT_ASSERT_EQUAL(std::string("ggx"),
                             defaultValue<scene_rdl2::rdl2::String>(obj, "distribution"));
        if (entry.first != sConductor) {
            CPPUNIT_ASSERT_EQUAL(std::string("R"),
                                 defaultValue<scene_rdl2::rdl2::String>(obj, "scatter_mode"));
        }
    }

    SceneObject* dielectric = scene.create(sDielectric);
    assertColor(Color(1.f), defaultValue<scene_rdl2::rdl2::Rgb>(dielectric, "tint"));
    CPPUNIT_ASSERT_DOUBLES_EQUAL(1.5f, defaultValue<float>(dielectric, "ior"), sTolerance);
    CPPUNIT_ASSERT(bindable(dielectric, "tint"));
    CPPUNIT_ASSERT(bindable(dielectric, "ior"));

    SceneObject* conductor = scene.create(sConductor);
    assertColor(Color(0.183f, 0.421f, 1.373f),
                defaultValue<scene_rdl2::rdl2::Rgb>(conductor, "ior"));
    assertColor(Color(3.424f, 2.346f, 1.770f),
                defaultValue<scene_rdl2::rdl2::Rgb>(conductor, "extinction"));
    CPPUNIT_ASSERT(bindable(conductor, "ior"));
    CPPUNIT_ASSERT(bindable(conductor, "extinction"));

    SceneObject* schlick = scene.create(sSchlick);
    for (const std::string& name : {"color0", "color82", "color90"}) {
        assertColor(Color(1.f), defaultValue<scene_rdl2::rdl2::Rgb>(schlick, name));
    }
    CPPUNIT_ASSERT_DOUBLES_EQUAL(5.f, defaultValue<float>(schlick, "exponent"), sTolerance);
    CPPUNIT_ASSERT(bindable(schlick, "color0"));
}

void
TestClosureMicrofacet::testDielectricScatterModes()
{
    const float weight = 0.7f;
    const float F = weight * dielectricF0(1.5f);
    const Vec2f alpha(0.09f, 0.09f);
    {
        Scene scene;
        const std::vector<Lobe> lobes = scene.shade(microfacet(scene, sDielectric, weight, alpha, "R"));
        CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(lobes.size()));
        CPPUNIT_ASSERT_EQUAL(sGlossyReflection, lobes[0].mType);
        assertColor(Color(1.f), lobes[0].mScale);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(F, lobes[0].mFresnel, sTolerance);
    }
    {
        Scene scene;
        const std::vector<Lobe> lobes = scene.shade(microfacet(scene, sDielectric, weight, alpha, "T"));
        CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(lobes.size()));
        CPPUNIT_ASSERT_EQUAL(sGlossyTransmission, lobes[0].mType);
        assertColor(Color(weight), lobes[0].mScale);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(1.f, lobes[0].mFresnel, sTolerance);
    }
    {
        Scene scene;
        const std::vector<Lobe> lobes = scene.shade(microfacet(scene, sDielectric, weight, alpha, "RT"));
        CPPUNIT_ASSERT_EQUAL(2, static_cast<int>(lobes.size()));
        CPPUNIT_ASSERT_EQUAL(sGlossyReflection, lobes[0].mType);
        CPPUNIT_ASSERT_EQUAL(sGlossyTransmission, lobes[1].mType);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(F, lobes[0].mFresnel, sTolerance);
        assertColor(Color(weight), lobes[1].mScale);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(1.f - F, lobes[1].mFresnel, sTolerance);
    }
    {
        Scene scene;
        const std::vector<Lobe> lobes =
            scene.shade(microfacet(scene, sDielectric, weight, alpha, "unknown"));
        CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(lobes.size()));
        CPPUNIT_ASSERT_EQUAL(sGlossyReflection, lobes[0].mType);
    }
}

void
TestClosureMicrofacet::testSchlickScatterModes()
{
    const float weight = 0.6f;
    const Color color0(0.3f, 0.5f, 0.7f);
    const Vec2f alpha(0.09f, 0.09f);
    const float F = weight * color0.r;
    {
        Scene scene;
        SceneObject* schlick = microfacet(scene, sSchlick, weight, alpha, "R");
        setColor(schlick, "color0", color0);
        const std::vector<Lobe> lobes = scene.shade(schlick);
        CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(lobes.size()));
        CPPUNIT_ASSERT_EQUAL(sGlossyReflection, lobes[0].mType);
        assertColor(Color(1.f), lobes[0].mScale);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(F, lobes[0].mFresnel, sTolerance);
    }
    {
        Scene scene;
        SceneObject* schlick = microfacet(scene, sSchlick, weight, alpha, "T");
        setColor(schlick, "color0", color0);
        const std::vector<Lobe> lobes = scene.shade(schlick);
        CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(lobes.size()));
        CPPUNIT_ASSERT_EQUAL(sGlossyTransmission, lobes[0].mType);
        assertColor(Color(weight), lobes[0].mScale);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(1.f, lobes[0].mFresnel, sTolerance);
    }
    {
        Scene scene;
        SceneObject* schlick = microfacet(scene, sSchlick, weight, alpha, "RT");
        setColor(schlick, "color0", color0);
        const std::vector<Lobe> lobes = scene.shade(schlick);
        CPPUNIT_ASSERT_EQUAL(2, static_cast<int>(lobes.size()));
        CPPUNIT_ASSERT_EQUAL(sGlossyReflection, lobes[0].mType);
        CPPUNIT_ASSERT_EQUAL(sGlossyTransmission, lobes[1].mType);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(F, lobes[0].mFresnel, sTolerance);
        // The transmission is added under the reflection, so lobes[1] is the
        // 1 - F wrapper and the weight sits on the lobe it wraps.
        assertColor(Color(1.f), lobes[1].mScale);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(1.f - F, lobes[1].mFresnel, sTolerance);
        assertColor(weight * (Color(1.f) - weight * color0), lobes[1].mAlbedo, sAlbedoTolerance);
    }
}

void
TestClosureMicrofacet::testConductor()
{
    Scene scene;
    const std::vector<Lobe> lobes =
        scene.shade(microfacet(scene, sConductor, 1.f, Vec2f(0.09f, 0.09f)));
    CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(lobes.size()));
    CPPUNIT_ASSERT_EQUAL(sGlossyReflection, lobes[0].mType);
    assertColor(Color(1.f), lobes[0].mScale);
    assertVec(sZ, lobes[0].mNormal);
}

void
TestClosureMicrofacet::testIsotropicAndAnisotropic()
{
    const Vec2f iso(0.09f, 0.09f);
    const Vec2f aniso(0.04f, 0.16f);
    for (const std::string& className : {sDielectric, sConductor, sSchlick}) {
        Scene scene;
        const std::vector<Lobe> isoLobes = scene.shade(microfacet(scene, className, 1.f, iso));
        CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(isoLobes.size()));
        CPPUNIT_ASSERT_EQUAL(sGlossyReflection, isoLobes[0].mType);
        assertRoughness(Vec2f(0.3f, 0.3f), isoLobes[0]);

        const std::vector<Lobe> anisoLobes = scene.shade(microfacet(scene, className, 1.f, aniso));
        CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(anisoLobes.size()));
        CPPUNIT_ASSERT_EQUAL(sGlossyReflection, anisoLobes[0].mType);
        assertRoughness(Vec2f(0.2f, 0.4f), anisoLobes[0]);
    }

    // MoonRay's anisotropic transmission lobe averages its two roughnesses.
    for (const std::string& className : {sDielectric, sSchlick}) {
        Scene scene;
        const std::vector<Lobe> lobes = scene.shade(microfacet(scene, className, 1.f, aniso, "RT"));
        CPPUNIT_ASSERT_EQUAL(2, static_cast<int>(lobes.size()));
        assertRoughness(Vec2f(0.2f, 0.4f), lobes[0]);
        assertRoughness(Vec2f(0.3f, 0.3f), lobes[1]);
    }
}

void
TestClosureMicrofacet::testRoughnessIsSqrtAlpha()
{
    // The lobes square what they are given, so they must store sqrt(alpha)
    // for MaterialX's alpha to be the distribution's.
    for (const float alpha : {0.01f, 0.25f, 0.64f, 1.f}) {
        for (const std::string& className : {sDielectric, sConductor, sSchlick}) {
            Scene scene;
            const std::vector<Lobe> lobes =
                scene.shade(microfacet(scene, className, 1.f, Vec2f(alpha, alpha)));
            CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(lobes.size()));
            assertRoughness(Vec2f(std::sqrt(alpha)), lobes[0]);
        }
        Scene scene;
        const std::vector<Lobe> lobes =
            scene.shade(microfacet(scene, sDielectric, 1.f, Vec2f(alpha, alpha), "T"));
        CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(lobes.size()));
        assertRoughness(Vec2f(std::sqrt(alpha)), lobes[0]);
    }

    Scene scene;
    const std::vector<Lobe> clamped =
        scene.shade(microfacet(scene, sDielectric, 1.f, Vec2f(4.f, 4.f)));
    CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(clamped.size()));
    assertRoughness(Vec2f(1.f), clamped[0]);
}

void
TestClosureMicrofacet::testConductorFresnel()
{
    const float weight = 0.8f;
    const std::vector<std::pair<float, float>> iors = {{0.183f, 3.424f}, {1.5f, 0.f}, {0.2f, 2.f}};
    for (const auto& ior : iors) {
        for (const Vec2f& alpha : {Vec2f(0.09f, 0.09f), Vec2f(0.04f, 0.16f)}) {
            Scene scene;
            SceneObject* conductor = microfacet(scene, sConductor, weight, alpha);
            setColor(conductor, "ior", Color(ior.first, 1.f, 1.f));
            setColor(conductor, "extinction", Color(ior.second, 0.f, 0.f));
            const std::vector<Lobe> lobes = scene.shade(conductor);
            CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(lobes.size()));
            CPPUNIT_ASSERT_DOUBLES_EQUAL(weight * conductorF0(ior.first, ior.second),
                                         lobes[0].mFresnel, sTolerance);
        }
    }
}

void
TestClosureMicrofacet::testConductorAverageFresnel()
{
    const std::vector<std::pair<Color, Color>> iors = {
        {Color(0.183f, 0.421f, 1.373f), Color(3.424f, 2.346f, 1.770f)},
        {Color(1.5f, 1.f, 0.05f), Color(0.f, 0.5f, 20.f)},
        {Color(0.f), Color(0.f)}};
    for (const auto& ior : iors) {
        const ConductorFresnel fresnel(ior.first, ior.second);
        const int steps = 4096;
        Color expected(0.f);
        for (int i = 0; i < steps; ++i) {
            const float mu = (i + 0.5f) / steps;
            expected = expected + fresnel.eval(mu) * (2.f * mu / steps);
        }
        const Color favg = averageConductorFresnelReflectance(ior.first, ior.second);
        assertColor(expected, favg, sAlbedoTolerance);

        const MicrofacetIsotropicBRDF isotropic(ior.first, ior.second, sZ, 0.5f,
                                                ispc::MICROFACET_DISTRIBUTION_GGX,
                                                ispc::MICROFACET_GEOMETRIC_SMITH);
        assertColor(favg, isotropic.getFavg());
        const MicrofacetAnisotropicBRDF anisotropic(ior.first, ior.second, sZ, 0.5f, 0.7f,
                                                    Vec3f(1.f, 0.f, 0.f),
                                                    ispc::MICROFACET_DISTRIBUTION_GGX,
                                                    ispc::MICROFACET_GEOMETRIC_SMITH);
        assertColor(favg, anisotropic.getFavg());
    }

    // Above roughness 0.5 the compensation term is in the lobe's albedo, so
    // the shade's scalar and vector comparison covers the ISPC Favg too.
    Scene scene;
    SceneObject* gold = microfacet(scene, sConductor, 1.f, Vec2f(0.81f, 0.81f));
    const std::vector<Lobe> lobes = scene.shade(gold);
    CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(lobes.size()));
    CPPUNIT_ASSERT(lobes[0].mAlbedo.b < lobes[0].mAlbedo.r);
}

void
TestClosureMicrofacet::testDielectricOverBase()
{
    const float weight = 0.7f;
    for (const float ior : {1.5f, 2.f}) {
        for (const Vec2f& alpha : {Vec2f(0.09f, 0.09f), Vec2f(0.04f, 0.16f)}) {
            Scene scene;
            SceneObject* dielectric = microfacet(scene, sDielectric, weight, alpha);
            Scene::set(dielectric, "ior", ior);
            const std::vector<Lobe> lobes = scene.shade(overBase(scene, dielectric));
            CPPUNIT_ASSERT_EQUAL(2, static_cast<int>(lobes.size()));
            CPPUNIT_ASSERT_EQUAL(sGlossyReflection, lobes[0].mType);
            CPPUNIT_ASSERT_EQUAL(sDiffuseReflection, lobes[1].mType);

            const float throughput = 1.f - weight * dielectricF0(ior);
            assertColor(Color(1.f), lobes[1].mScale);
            CPPUNIT_ASSERT_DOUBLES_EQUAL(throughput, lobes[1].mFresnel, sAlbedoTolerance);
            assertColor(Color(0.5f * throughput), lobes[1].mAlbedo, sAlbedoTolerance);
        }
    }
}

void
TestClosureMicrofacet::testSchlickOverBase()
{
    const float weight = 0.6f;
    const Color color0(0.3f, 0.5f, 0.7f);
    for (const Vec2f& alpha : {Vec2f(0.09f, 0.09f), Vec2f(0.04f, 0.16f)}) {
        Scene scene;
        SceneObject* schlick = microfacet(scene, sSchlick, weight, alpha);
        setColor(schlick, "color0", color0);
        // Dropped inputs must not change the result.
        setColor(schlick, "color82", Color(0.1f));
        setColor(schlick, "color90", Color(0.2f));
        Scene::set(schlick, "exponent", 3.f);
        const std::vector<Lobe> lobes = scene.shade(overBase(scene, schlick));
        CPPUNIT_ASSERT_EQUAL(2, static_cast<int>(lobes.size()));
        CPPUNIT_ASSERT_EQUAL(sGlossyReflection, lobes[0].mType);
        CPPUNIT_ASSERT_EQUAL(sDiffuseReflection, lobes[1].mType);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(weight * color0.r, lobes[0].mFresnel, sTolerance);

        const Color throughput = Color(1.f) - weight * color0;
        assertColor(Color(1.f), lobes[1].mScale);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(throughput.r, lobes[1].mFresnel, sAlbedoTolerance);
        assertColor(0.5f * throughput, lobes[1].mAlbedo, sAlbedoTolerance);
    }
}

void
TestClosureMicrofacet::testZeroWeight()
{
    const std::vector<std::pair<std::string, std::string>> cases = {
        {sDielectric, "R"}, {sDielectric, "T"}, {sDielectric, "RT"},
        {sConductor, "R"},
        {sSchlick, "R"}, {sSchlick, "T"}, {sSchlick, "RT"}};
    for (const auto& entry : cases) {
        for (const Vec2f& alpha : {Vec2f(0.09f, 0.09f), Vec2f(0.04f, 0.16f)}) {
            Scene scene;
            const std::vector<Lobe> none =
                scene.shade(microfacet(scene, entry.first, 0.f, alpha, entry.second));
            CPPUNIT_ASSERT_EQUAL(0, static_cast<int>(none.size()));

            const std::vector<Lobe> clamped =
                scene.shade(microfacet(scene, entry.first, 1.5f, alpha, entry.second));
            CPPUNIT_ASSERT(!clamped.empty());
            for (const Lobe& lobe : clamped) {
                CPPUNIT_ASSERT(lobe.mScale.r <= 1.f + sTolerance);
            }
        }
    }
}

void
TestClosureMicrofacet::testEnergyCompensationScalesLobes()
{
    // Reflection lobes only add their compensation term above roughness 0.5,
    // where its one-sample weight becomes non-zero.
    const float roughness = 0.8f;
    const float etaI = 1.f;
    const float etaT = 1.5f;
    float favg, favgInv;
    averageFresnelReflectance(etaT / etaI, favg, favgInv);
    const Color white(1.f);

    {
        ConductorFresnel fresnel(Color(0.183f), Color(3.424f));
        CookTorranceBsdfLobe beckmann(sZ, roughness, white, white);
        CookTorranceBsdfLobe beckmannPlain(sZ, roughness);
        assertReflectionScales(beckmann, beckmannPlain, fresnel);

        GGXCookTorranceBsdfLobe ggx(sZ, roughness, white, white);
        GGXCookTorranceBsdfLobe ggxPlain(sZ, roughness);
        assertReflectionScales(ggx, ggxPlain, fresnel);
    }

    {
        DielectricFresnel fresnel(etaI, etaT);
        CookTorranceBsdfLobe beckmann(sZ, roughness, white * favg, white * favgInv,
                                      etaI, etaT, true);
        CookTorranceBsdfLobe beckmannPlain(sZ, roughness, Color(0.f), Color(0.f),
                                           etaI, etaT, true);
        assertReflectionScales(beckmann, beckmannPlain, fresnel);

        GGXCookTorranceBsdfLobe ggx(sZ, roughness, white * favg, white * favgInv,
                                    etaI, etaT, true);
        GGXCookTorranceBsdfLobe ggxPlain(sZ, roughness, Color(0.f), Color(0.f),
                                         etaI, etaT, true);
        assertReflectionScales(ggx, ggxPlain, fresnel);
    }

    {
        DielectricFresnel top(etaI, etaT);
        OneMinusFresnel fresnel(&top);
        TransmissionCookTorranceBsdfLobe trans(sZ, roughness, etaI, etaT, white, favg, favgInv);
        const float full = evalLobe(trans, sWiT, Color(1.f), &fresnel);
        assertHalf(full, evalLobe(trans, sWiT, Color(0.5f), &fresnel));
    }
}

void
TestClosureMicrofacet::testEnergyCompensationScalesClosures()
{
    const Vec2f alpha(0.25f, 0.25f);
    const auto multiplied = [](Scene& scene, SceneObject* bsdf) {
        SceneObject* mul = scene.create("ND_multiply_bsdfF");
        Scene::connect(mul, "in1", bsdf);
        Scene::set(mul, "in2", 0.5f);
        return mul;
    };

    {
        Scene scene;
        const std::vector<Lobe> full = scene.shade(microfacet(scene, sConductor, 1.f, alpha));
        const std::vector<Lobe> weighted = scene.shade(microfacet(scene, sConductor, 0.5f, alpha));
        const std::vector<Lobe> scaled =
            scene.shade(multiplied(scene, microfacet(scene, sConductor, 1.f, alpha)));
        CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(full.size()));
        CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(weighted.size()));
        CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(scaled.size()));
        assertHalf(full[0].mEval, weighted[0].mEval);
        assertHalf(full[0].mEval, scaled[0].mEval);
    }

    {
        Scene scene;
        const std::vector<Lobe> full =
            scene.shade(microfacet(scene, sDielectric, 1.f, alpha, "RT"));
        const std::vector<Lobe> scaled =
            scene.shade(multiplied(scene, microfacet(scene, sDielectric, 1.f, alpha, "RT")));
        CPPUNIT_ASSERT_EQUAL(2, static_cast<int>(full.size()));
        CPPUNIT_ASSERT_EQUAL(2, static_cast<int>(scaled.size()));
        CPPUNIT_ASSERT_EQUAL(sGlossyReflection, full[0].mType);
        CPPUNIT_ASSERT_EQUAL(sGlossyTransmission, full[1].mType);
        assertHalf(full[0].mEval, scaled[0].mEval);
        assertHalf(full[1].mEvalT, scaled[1].mEvalT);
    }

    {
        Scene scene;
        const std::vector<Lobe> full =
            scene.shade(microfacet(scene, sDielectric, 1.f, alpha, "R"));
        const std::vector<Lobe> weighted =
            scene.shade(microfacet(scene, sDielectric, 0.5f, alpha, "R"));
        CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(full.size()));
        CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(weighted.size()));
        assertHalf(full[0].mEval, weighted[0].mEval);
    }

    {
        Scene scene;
        const std::vector<Lobe> full =
            scene.shade(microfacet(scene, sDielectric, 1.f, alpha, "T"));
        const std::vector<Lobe> weighted =
            scene.shade(microfacet(scene, sDielectric, 0.5f, alpha, "T"));
        CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(full.size()));
        CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(weighted.size()));
        CPPUNIT_ASSERT_EQUAL(sGlossyTransmission, full[0].mType);
        assertHalf(full[0].mEvalT, weighted[0].mEvalT);
    }
}
