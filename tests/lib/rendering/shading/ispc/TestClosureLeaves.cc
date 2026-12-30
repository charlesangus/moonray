// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file TestClosureLeaves.cc

#include "TestClosureLeaves.h"
#include "TestClosureLeavesv_ispc_stubs.h"

#include <moonray/rendering/mcrt_common/ThreadLocalState.h>
#include <moonray/rendering/shading/BsdfBuilder.h>
#include <moonray/rendering/shading/Intersection.h>
#include <moonray/rendering/shading/ShadingTLState.h>
#include <moonray/rendering/shading/State.h>
#include <moonray/rendering/shading/ThreadLocalObjectState.h>
#include <moonray/rendering/shading/bsdf/Bsdf.h>
#include <moonray/rendering/shading/bsdf/BsdfSlice.h>
#include <moonray/rendering/shading/bsdf/Fresnel.h>
#include <moonray/rendering/shading/bsdf/fabric/VelvetAlbedo.h>
#include <moonray/rendering/shading/ispc/Shadingv.h>

#include <scene_rdl2/common/math/Color.h>
#include <scene_rdl2/common/math/Constants.h>
#include <scene_rdl2/render/util/Memory.h>
#include <scene_rdl2/scene/rdl2/rdl2.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

using namespace moonray;
using namespace moonray::shading;
using moonray::shading::unittest::TestClosureLeaves;
using scene_rdl2::math::Color;
using scene_rdl2::math::Vec3f;
using scene_rdl2::rdl2::AttributeType;
using scene_rdl2::rdl2::SceneObject;

namespace {

const float sTolerance = 1e-5f;
const float sAlbedoTolerance = 1e-4f;
const Vec3f sZ(0.f, 0.f, 1.f);

// Keep in sync with TestClosureLeavesv.ispc
const int sResultMax = 4;
const int sResultLobeCount = 0;
const int sResultLobes = 1;
const int sLobeType = 0;
const int sLobeScale = 1;
const int sLobeAlbedo = 4;
const int sLobeFresnel = 7;
const int sLobeNormal = 8;
const int sLobeEval = 11;
const int sLobeSize = 12;
const int sResultSize = sResultLobes + sResultMax * sLobeSize;

const int sDiffuseReflection = BsdfLobe::REFLECTION | BsdfLobe::DIFFUSE;
const int sDiffuseTransmission = BsdfLobe::TRANSMISSION | BsdfLobe::DIFFUSE;
const int sGlossyReflection = BsdfLobe::REFLECTION | BsdfLobe::GLOSSY;

struct Lobe
{
    int mType;
    Color mScale;
    Color mAlbedo;
    float mFresnel;
    Vec3f mNormal;
    float mEval;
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

// MaterialX's Oren-Nayar A term for sigma in radians, which is all that is
// left of the model when light arrives along the view direction.
float
orenNayarA(float sigma)
{
    const float s2 = sigma * sigma;
    return 1.f - 0.5f * s2 / (s2 + 0.33f);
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
            lobes.push_back({static_cast<int>(lobe->getType()),
                             lobe->getScale(),
                             lobe->albedo(slice),
                             fresnel ? fresnel->eval(1.f).r : 1.f,
                             Vec3f(normal[0], normal[1], normal[2]),
                             lobe->eval(slice, sZ).r});
        }
        return lobes;
    }

    void shadeVectorAndCompare(const scene_rdl2::rdl2::Material* material,
                               const std::vector<Lobe>& scalar)
    {
        CPPUNIT_ASSERT_EQUAL(static_cast<int>(VLEN), ispc::leafTestLaneCount());
        CPPUNIT_ASSERT_EQUAL(sResultSize, ispc::leafTestResultSize());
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
        ispc::runLeafTest(reinterpret_cast<ispc::ShadingTLState*>(mTls),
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
                assertColor(s.mAlbedo,
                            Color(l[sLobeAlbedo], l[sLobeAlbedo + 1], l[sLobeAlbedo + 2]),
                            sAlbedoTolerance);
                CPPUNIT_ASSERT_DOUBLES_EQUAL(s.mFresnel, l[sLobeFresnel], sAlbedoTolerance);
                assertVec(s.mNormal,
                          Vec3f(l[sLobeNormal], l[sLobeNormal + 1], l[sLobeNormal + 2]));
                CPPUNIT_ASSERT_DOUBLES_EQUAL(s.mEval, l[sLobeEval], sAlbedoTolerance);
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

SceneObject*
leaf(Scene& scene, const std::string& className, float weight, const Color& color)
{
    SceneObject* object = scene.create(className);
    Scene::set(object, "weight", weight);
    Scene::set(object, "color", scene_rdl2::rdl2::Rgb(color.r, color.g, color.b));
    return object;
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

float
defaultFloat(SceneObject* object, const std::string& name)
{
    return object->getSceneClass().getAttribute(name)->getDefaultValue<float>();
}

Color
defaultColor(SceneObject* object, const std::string& name)
{
    return object->getSceneClass().getAttribute(name)->getDefaultValue<scene_rdl2::rdl2::Rgb>();
}

} // end anonymous namespace

void
TestClosureLeaves::testAttributes()
{
    Scene scene;
    const AttributeType object = AttributeType::TYPE_SCENE_OBJECT;
    const AttributeType real = AttributeType::TYPE_FLOAT;
    const AttributeType rgb = AttributeType::TYPE_RGB;
    const AttributeType boolean = AttributeType::TYPE_BOOL;
    const AttributeType string = AttributeType::TYPE_STRING;

    const std::vector<std::pair<std::string, std::vector<std::pair<std::string, AttributeType>>>>
        classes = {
            {"ND_oren_nayar_diffuse_bsdf", {{"weight", real}, {"color", rgb}, {"roughness", real},
                                            {"normal", object}, {"energy_compensation", boolean}}},
            {"ND_burley_diffuse_bsdf",     {{"weight", real}, {"color", rgb}, {"roughness", real},
                                            {"normal", object}}},
            {"ND_translucent_bsdf",        {{"weight", real}, {"color", rgb}, {"normal", object}}},
            {"ND_sheen_bsdf",              {{"weight", real}, {"color", rgb}, {"roughness", real},
                                            {"normal", object}, {"mode", string}}},
        };

    for (const auto& entry : classes) {
        SceneObject* obj = scene.create(entry.first);
        CPPUNIT_ASSERT(obj->asA<scene_rdl2::rdl2::Material>());
        const scene_rdl2::rdl2::SceneClass& sceneClass = obj->getSceneClass();
        for (const auto& attribute : entry.second) {
            assertAttribute(sceneClass, attribute.first, attribute.second);
        }
        CPPUNIT_ASSERT(sceneClass.getAttribute("weight")->isBindable());
        CPPUNIT_ASSERT(sceneClass.getAttribute("color")->isBindable());
        CPPUNIT_ASSERT(scene_rdl2::rdl2::INTERFACE_NORMALMAP ==
                       sceneClass.getAttribute("normal")->getObjectType());
        CPPUNIT_ASSERT(!sceneClass.getAttribute("normal")->getDefaultValue<SceneObject*>());
        CPPUNIT_ASSERT_DOUBLES_EQUAL(1.f, defaultFloat(obj, "weight"), sTolerance);
        // hasAttribute() is not const-qualified in scene_rdl2
        if (const_cast<scene_rdl2::rdl2::SceneClass&>(sceneClass).hasAttribute("roughness")) {
            CPPUNIT_ASSERT(sceneClass.getAttribute("roughness")->isBindable());
        } else {
            CPPUNIT_ASSERT_EQUAL(std::string("ND_translucent_bsdf"), entry.first);
        }
    }

    SceneObject* orenNayar = scene.create("ND_oren_nayar_diffuse_bsdf");
    assertColor(Color(0.18f), defaultColor(orenNayar, "color"));
    CPPUNIT_ASSERT_DOUBLES_EQUAL(0.f, defaultFloat(orenNayar, "roughness"), sTolerance);
    CPPUNIT_ASSERT(!orenNayar->getSceneClass().getAttribute("energy_compensation")
                       ->getDefaultValue<bool>());

    SceneObject* burley = scene.create("ND_burley_diffuse_bsdf");
    assertColor(Color(0.18f), defaultColor(burley, "color"));
    CPPUNIT_ASSERT_DOUBLES_EQUAL(0.f, defaultFloat(burley, "roughness"), sTolerance);

    SceneObject* translucent = scene.create("ND_translucent_bsdf");
    assertColor(Color(1.f), defaultColor(translucent, "color"));

    SceneObject* sheen = scene.create("ND_sheen_bsdf");
    assertColor(Color(1.f), defaultColor(sheen, "color"));
    CPPUNIT_ASSERT_DOUBLES_EQUAL(0.3f, defaultFloat(sheen, "roughness"), sTolerance);
    CPPUNIT_ASSERT_EQUAL(std::string("conty_kulla"),
        sheen->getSceneClass().getAttribute("mode")->getDefaultValue<scene_rdl2::rdl2::String>());
}

void
TestClosureLeaves::testOrenNayar()
{
    Scene scene;
    const Color color(0.2f, 0.4f, 0.8f);
    SceneObject* orenNayar = leaf(scene, "ND_oren_nayar_diffuse_bsdf", 0.7f, color);

    const std::vector<Lobe> lobes = scene.shade(orenNayar);
    CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(lobes.size()));
    CPPUNIT_ASSERT_EQUAL(sDiffuseReflection, lobes[0].mType);
    assertColor(Color(0.7f), lobes[0].mScale);
    assertColor(0.7f * color, lobes[0].mAlbedo);
    CPPUNIT_ASSERT_DOUBLES_EQUAL(1.f, lobes[0].mFresnel, sTolerance);
}

void
TestClosureLeaves::testOrenNayarRoughnessIsSigma()
{
    for (const float sigma : {0.f, 0.5f, 1.2f}) {
        Scene scene;
        SceneObject* orenNayar = leaf(scene, "ND_oren_nayar_diffuse_bsdf", 1.f, Color(1.f));
        Scene::set(orenNayar, "roughness", sigma);

        const std::vector<Lobe> lobes = scene.shade(orenNayar);
        CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(lobes.size()));
        CPPUNIT_ASSERT_DOUBLES_EQUAL(orenNayarA(sigma) * scene_rdl2::math::sOneOverPi,
                                     lobes[0].mEval, sTolerance);
    }
}

void
TestClosureLeaves::testBurley()
{
    Scene scene;
    const Color color(0.6f, 0.3f, 0.1f);
    SceneObject* burley = leaf(scene, "ND_burley_diffuse_bsdf", 0.5f, color);
    Scene::set(burley, "roughness", 0.5f);

    const std::vector<Lobe> lobes = scene.shade(burley);
    CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(lobes.size()));
    CPPUNIT_ASSERT_EQUAL(sDiffuseReflection, lobes[0].mType);
    assertColor(Color(0.5f), lobes[0].mScale);
    assertColor(0.5f * color, lobes[0].mAlbedo);
    CPPUNIT_ASSERT_DOUBLES_EQUAL(0.5f * color.r * orenNayarA(0.5f) * scene_rdl2::math::sOneOverPi,
                                 lobes[0].mEval, sTolerance);
}

void
TestClosureLeaves::testTranslucent()
{
    Scene scene;
    const Color color(0.9f, 0.5f, 0.25f);
    SceneObject* translucent = leaf(scene, "ND_translucent_bsdf", 0.8f, color);

    const std::vector<Lobe> lobes = scene.shade(translucent);
    CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(lobes.size()));
    CPPUNIT_ASSERT_EQUAL(sDiffuseTransmission, lobes[0].mType);
    assertColor(Color(0.8f), lobes[0].mScale);
    assertColor(0.8f * color, lobes[0].mAlbedo);
    assertVec(-sZ, lobes[0].mNormal);
}

void
TestClosureLeaves::testSheen()
{
    Scene scene;
    const Color color(1.f, 0.5f, 0.25f);
    SceneObject* sheen = leaf(scene, "ND_sheen_bsdf", 0.6f, color);
    Scene::set(sheen, "roughness", 0.4f);

    const std::vector<Lobe> lobes = scene.shade(sheen);
    CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(lobes.size()));
    CPPUNIT_ASSERT_EQUAL(sGlossyReflection, lobes[0].mType);
    assertColor(Color(0.6f), lobes[0].mScale);
    const float albedo = VelvetAlbedo::at(1.f, 0.4f);
    CPPUNIT_ASSERT(albedo > 0.f && albedo < 1.f);
    assertColor(0.6f * albedo * color, lobes[0].mAlbedo, sAlbedoTolerance);
}

void
TestClosureLeaves::testSheenOverBase()
{
    // The colour stays out of the attenuation, as in MaterialX.
    for (const Color& color : {Color(1.f), Color(0.25f, 0.5f, 1.f)}) {
        Scene scene;
        SceneObject* sheen = leaf(scene, "ND_sheen_bsdf", 0.6f, color);
        SceneObject* base = scene.create("TestLobeMaterial");
        SceneObject* layer = scene.create("ND_layer_bsdf");
        Scene::connect(layer, "top", sheen);
        Scene::connect(layer, "base", base);

        const std::vector<Lobe> lobes = scene.shade(layer);
        CPPUNIT_ASSERT_EQUAL(2, static_cast<int>(lobes.size()));
        CPPUNIT_ASSERT_EQUAL(sGlossyReflection, lobes[0].mType);
        CPPUNIT_ASSERT_EQUAL(sDiffuseReflection, lobes[1].mType);

        const float throughput = 1.f - 0.6f * VelvetAlbedo::at(1.f, 0.3f);
        assertColor(Color(1.f), lobes[1].mScale);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(throughput, lobes[1].mFresnel, sAlbedoTolerance);
        assertColor(Color(0.5f * throughput), lobes[1].mAlbedo, sAlbedoTolerance);
    }
}

void
TestClosureLeaves::testWeightClamped()
{
    for (const std::string& className : {"ND_oren_nayar_diffuse_bsdf", "ND_burley_diffuse_bsdf",
                                          "ND_translucent_bsdf", "ND_sheen_bsdf"}) {
        Scene scene;
        const std::vector<Lobe> over = scene.shade(leaf(scene, className, 1.5f, Color(1.f)));
        CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(over.size()));
        assertColor(Color(1.f), over[0].mScale);

        const std::vector<Lobe> none = scene.shade(leaf(scene, className, 0.f, Color(1.f)));
        CPPUNIT_ASSERT_EQUAL(0, static_cast<int>(none.size()));
    }
}

void
TestClosureLeaves::testUnsetNormal()
{
    const Vec3f N = scene_rdl2::math::normalize(Vec3f(0.f, 0.6f, 0.8f));
    const std::vector<std::pair<std::string, Vec3f>> classes = {
        {"ND_oren_nayar_diffuse_bsdf", N},
        {"ND_burley_diffuse_bsdf",     N},
        {"ND_translucent_bsdf",        -N},
        {"ND_sheen_bsdf",              N},
    };
    for (const auto& entry : classes) {
        Scene scene;
        scene.setShadingNormal(N);
        const std::vector<Lobe> lobes = scene.shade(leaf(scene, entry.first, 1.f, Color(0.5f)));
        CPPUNIT_ASSERT_EQUAL(1, static_cast<int>(lobes.size()));
        assertVec(entry.second, lobes[0].mNormal);
    }
}
